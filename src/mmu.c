#include "mmu.h"

#include "cpu.h"
#include "kprintf.h"
#include "obp.h"

uint64_t iomap_ttes[IOMAP_SLOTS];
static unsigned iomap_used;

#define TTE_SZ_4MB (3UL << 61)
#define TTE_IE     (1UL << 59)

extern char _kernel_start[], _etext[], _kernel_end[];

int dtlb_lock(uint64_t va, uint64_t tte);
int itlb_lock(uint64_t va, uint64_t tte);

static uint64_t locked_tte(uint64_t va)
{
    uint64_t pa = prom_translate(va);

    if (pa == UINT64_MAX)
        panic("mmu: OBP has no mapping for %p", (void *)va);
    return TTE_V | (pa & TTE_PA_MASK) | TTE_L | TTE_CP | TTE_CV | TTE_P | TTE_W;
}

void mmu_init(void)
{
    unsigned dpages = 0, ipages = 0, inserted = 0;

    for (uint64_t va = (uint64_t)_kernel_start; va < (uint64_t)_kernel_end;
         va += PAGE_SIZE) {
        uint64_t tte = locked_tte(va);

        inserted += dtlb_lock(va, tte);
        dpages++;
        if (va < (uint64_t)_etext) {
            inserted += itlb_lock(va, tte);
            ipages++;
        }
    }
    kprintf("mmu: image %p-%p, locked %u dtlb + %u itlb pages (%u new)\n",
            (void *)_kernel_start, (void *)_kernel_end, dpages, ipages,
            inserted);
}

void *mmu_map_io(uint64_t phys, uint64_t size, enum mmu_io_t kind)
{
    uint64_t base = phys & ~(IOMAP_PAGE - 1);
    uint64_t pages = (phys - base + size + IOMAP_PAGE - 1) / IOMAP_PAGE;
    uint64_t bits = TTE_V | TTE_SZ_4MB | TTE_P | TTE_W |
                    (kind != MMU_IO_MEMORY ? TTE_E : 0) |
                    (kind == MMU_IO_REGISTERS_LE ? TTE_IE : 0);
    uint64_t flags;
    unsigned first;

    if (size == 0)
        return nullptr;
    flags = irq_save();
    for (first = 0; first + pages <= iomap_used; first++) {
        uint64_t i;

        for (i = 0; i < pages; i++)
            if (iomap_ttes[first + i] != (bits | ((base + i * IOMAP_PAGE) & TTE_PA_MASK)))
                break;
        if (i == pages) {
            irq_restore(flags);
            return (void *)(IOMAP_BASE + first * IOMAP_PAGE + (phys - base));
        }
    }
    first = iomap_used;
    if (pages > IOMAP_SLOTS - first) {
        irq_restore(flags);
        return nullptr;
    }
    iomap_used += (unsigned)pages;
    for (uint64_t i = 0; i < pages; i++)
        iomap_ttes[first + i] = bits | ((base + i * IOMAP_PAGE) & TTE_PA_MASK);
    irq_restore(flags);
    kdebug("mmu: io %lx+%lx at %lx (%lu x 4MB%s)\n", base, pages * IOMAP_PAGE,
           IOMAP_BASE + first * IOMAP_PAGE, pages,
           kind == MMU_IO_REGISTERS ? ", E" : kind == MMU_IO_REGISTERS_LE ? ", E, IE" : "");
    return (void *)(IOMAP_BASE + first * IOMAP_PAGE + (phys - base));
}
