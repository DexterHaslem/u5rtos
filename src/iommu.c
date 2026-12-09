#include "iommu.h"

#include "cpu.h"
#include "errno.h"
#include "kprintf.h"
#include "lib.h"
#include "mmu.h"
#include "obp.h"
#include "pci.h"
#include "pmm.h"

/* Sabre IOMMU registers (Linux pci_sabre.c, QEMU sun4u_iommu.c). */
#define IOMMU_CONTROL 0x0200
#define IOMMU_TSBBASE 0x0208
#define IOMMU_FLUSH   0x0210
#define IOMMU_TAG     0xa580    /* 16 diagnostic IOTLB tags, then data */
#define IOMMU_DATA    0xa600
#define SABRE_WRSYNC  0x1c20

#define CTRL_TSBSZ_SHIFT 16
#define CTRL_TSBSZ    (7UL << CTRL_TSBSZ_SHIFT) /* 1K << n entries */
#define CTRL_TBWSZ    (1UL << 2)                /* 64K pages if set */
#define CTRL_DENAB    (1UL << 1)                /* diagnostic access */
#define CTRL_ENAB     (1UL << 0)

#define IOPTE_VALID   (1UL << 63)
#define IOPTE_PAGE    0x00007fffffffe000UL
#define IOPTE_CACHE   (1UL << 4)
#define IOPTE_WRITE   (1UL << 1)

#define DEFAULT_DVMA_BASE 0xc0000000u
#define DEFAULT_DVMA_SIZE 0x20000000u

static uint64_t regs;
static uint64_t obp_control, obp_tsbbase;
static uint64_t *tsb;
static uint64_t tsb_phys;
static uint32_t dvma_base, dvma_size;
static uint64_t mapped_top;        /* phys below this has a DVMA address */
static int active;

/* Clear the 16 IOTLB entries through the diagnostic registers. */
static void flush_iotlb(void)
{
    uint64_t control = phys_read64(regs + IOMMU_CONTROL);

    phys_write64(regs + IOMMU_CONTROL, control | CTRL_DENAB);
    for (int i = 0; i < 16; i++) {
        phys_write64(regs + IOMMU_TAG + i * 8, 0);
        phys_write64(regs + IOMMU_DATA + i * 8, 0);
    }
    (void)phys_read64(regs + SABRE_WRSYNC);
    phys_write64(regs + IOMMU_CONTROL, control);
}

/* The end of the highest bank in /memory "reg". */
static uint64_t ram_top(void)
{
    uint32_t cells[32];
    uint32_t mem = prom_finddevice("/memory");
    int len = prom_getprop(mem, "reg", cells, sizeof cells);
    uint64_t top = 0;

    if (len > (int)sizeof cells)
        len = sizeof cells;
    for (int i = 0; i + 4 <= len / 4; i += 4) {
        uint64_t end = ((uint64_t)cells[i] << 32 | cells[i + 1]) +
                       ((uint64_t)cells[i + 2] << 32 | cells[i + 3]);
        if (end > top)
            top = end;
    }
    return top;
}

/* size bytes, aligned to size (a power of two), from the page allocator. */
static uint64_t alloc_aligned(uint64_t size)
{
    size_t pages = pages_for(size);
    uint64_t run = pmm_alloc_pages(pages * 2);
    uint64_t start;

    if (!run)
        return 0;
    start = (run + size - 1) & ~(size - 1);
    if (start > run)
        pmm_free_pages(run, (start - run) / PAGE_SIZE);
    if (run + pages * 2 * PAGE_SIZE > start + size)
        pmm_free_pages(start + size, (run + pages * 2 * PAGE_SIZE - start - size) / PAGE_SIZE);
    return start;
}

/* Devices OBP left bus mastering would DMA through the old TSB. */
static void stop_bus_masters(void)
{
    for (struct pci_dev_t *d = pci_next(nullptr); d; d = pci_next(d)) {
        if (d->header_type != 0 || !(pci_cfg_read16(d, PCI_COMMAND) & PCI_COMMAND_MASTER))
            continue;
        pci_disable_master(d);
        kdebug("iommu: bus mastering off for %02x:%02x.%u\n", d->bus, d->dev, d->fn);
    }
}

void iommu_init(void)
{
    uint32_t vdma[2] = { DEFAULT_DVMA_BASE, DEFAULT_DVMA_SIZE };
    uint32_t sabre;
    uint64_t entries, top, control;
    unsigned code;

    regs = pci_sabre_regs();
    if (!regs) {
        kprintf("iommu: no host bridge, no DMA\n");
        return;
    }
    obp_control = phys_read64(regs + IOMMU_CONTROL);
    obp_tsbbase = phys_read64(regs + IOMMU_TSBBASE);

    sabre = pci_next(nullptr) ? pci_next(nullptr)->node : 0;   /* Sabre is 00:00.0 */
    if (!sabre || prom_getprop(sabre, "virtual-dma", vdma, sizeof vdma) != (int)sizeof vdma) {
        vdma[0] = DEFAULT_DVMA_BASE;
        vdma[1] = DEFAULT_DVMA_SIZE;
        kprintf("iommu: no virtual-dma property, using %x+%x\n", vdma[0], vdma[1]);
    }
    dvma_base = vdma[0];
    dvma_size = vdma[1];
    kprintf("iommu: OBP left control %lx, TSB %lx; window %x+%x\n",
            obp_control, obp_tsbbase, dvma_base, dvma_size);

    /* 8K pages: 1K entries (8 MB) << code, up to 128K entries (1 GB). */
    entries = dvma_size / PAGE_SIZE;
    for (code = 0; code < 7 && (1024UL << code) < entries; code++)
        ;
    entries = 1024UL << code;
    if ((dvma_base & (entries * PAGE_SIZE - 1)) != 0) {
        kprintf("iommu: window %x not aligned to its size, no DMA\n", dvma_base);
        return;
    }

    tsb_phys = alloc_aligned(entries * 8);
    if (!tsb_phys) {
        kprintf("iommu: no memory for a %lu KiB TSB, no DMA\n", entries * 8 >> 10);
        return;
    }
    tsb = phys_to_virt(tsb_phys);
    top = ram_top();
    mapped_top = top < entries * PAGE_SIZE ? top : entries * PAGE_SIZE;
    for (uint64_t i = 0; i < entries; i++)
        tsb[i] = i * PAGE_SIZE < mapped_top ?
                 IOPTE_VALID | IOPTE_CACHE | IOPTE_WRITE | ((i * PAGE_SIZE) & IOPTE_PAGE) : 0;
    __asm__ volatile("membar #Sync" : : : "memory");

    stop_bus_masters();

    control = obp_control & ~(CTRL_TSBSZ | CTRL_TBWSZ | CTRL_DENAB);
    phys_write64(regs + IOMMU_CONTROL, control & ~CTRL_ENAB);
    phys_write64(regs + IOMMU_TSBBASE, tsb_phys);
    flush_iotlb();
    phys_write64(regs + IOMMU_CONTROL, control | (uint64_t)code << CTRL_TSBSZ_SHIFT | CTRL_ENAB);
    active = 1;

    kprintf("iommu: TSB %lx (%lu entries), dvma %x..%lx = phys 0..%lx\n", tsb_phys,
            entries, dvma_base, dvma_base + mapped_top - 1, mapped_top - 1);
    if (mapped_top < top)
        kprintf("iommu: memory above %lx cannot be used for DMA\n", mapped_top);
}

void iommu_restore(void)
{
    if (!active)
        return;
    phys_write64(regs + IOMMU_CONTROL, obp_control & ~CTRL_ENAB);
    phys_write64(regs + IOMMU_TSBBASE, obp_tsbbase);
    flush_iotlb();
    phys_write64(regs + IOMMU_CONTROL, obp_control);
    active = 0;
}

uint32_t dma_addr(const void *virt)
{
    uint64_t phys = virt_to_phys(virt);

    if (!active)
        panic("dma_addr: no IOMMU");
    if (phys >= mapped_top)
        panic("dma_addr: %p is outside the DMA window", virt);
    return dvma_base + (uint32_t)phys;
}

void *dma_alloc(size_t bytes, uint32_t *dma)
{
    size_t pages = pages_for(bytes);
    uint64_t phys;
    void *virt;

    if (!active)
        return nullptr;
    phys = pmm_alloc_pages(pages);
    if (!phys)
        return nullptr;
    if (phys + pages * PAGE_SIZE > mapped_top) {
        pmm_free_pages(phys, pages);
        return nullptr;
    }
    virt = phys_to_virt(phys);
    memset(virt, 0, pages * PAGE_SIZE);
    *dma = dma_addr(virt);
    return virt;
}

void dma_free(void *virt, size_t bytes)
{
    pmm_free_pages(virt_to_phys(virt), pages_for(bytes));
}

void iommu_print(void)
{
    if (!active) {
        kprintf("iommu: off\n");
        return;
    }
    kprintf("iommu: control %lx, TSB %lx, dvma %x = phys 0, %lu MB mapped\n",
            phys_read64(regs + IOMMU_CONTROL), tsb_phys, dvma_base, mapped_top >> 20);
}
