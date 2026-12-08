/*
 * A bitmap over 8K physical pages, one bit each, set = in use. Only pages
 * OBP lists as available are ever free, so OBP's own memory and the
 * kernel image are never handed out.
 */
#include "pmm.h"

#include "cpu.h"
#include "kprintf.h"
#include "lib.h"
#include "mmu.h"
#include "obp.h"

extern char _kernel_start[], _kernel_end[];

static uint8_t *bitmap;
static size_t page_count;
static size_t free_count;
static size_t search_start;

static int page_used(size_t page)
{
    return bitmap[page / 8] >> (page % 8) & 1;
}

static void mark(size_t first, size_t count, int used)
{
    for (size_t page = first; page < first + count; page++) {
        if (used)
            bitmap[page / 8] |= (uint8_t)(1 << (page % 8));
        else
            bitmap[page / 8] &= (uint8_t)~(1 << (page % 8));
    }
}

/*
 * A real OBP leaves the pages it loaded us into out of "available", but
 * QEMU's firmware does not, so they are taken out by hand.
 */
static int overlaps_kernel(uint64_t base, uint64_t len)
{
    for (uint64_t va = (uint64_t)_kernel_start; va < (uint64_t)_kernel_end;
         va += PAGE_SIZE) {
        uint64_t pa = prom_translate(va);

        if (pa < base + len && pa + PAGE_SIZE > base)
            return 1;
    }
    return 0;
}

static void reserve_kernel(void)
{
    for (uint64_t va = (uint64_t)_kernel_start; va < (uint64_t)_kernel_end;
         va += PAGE_SIZE) {
        uint64_t pa = prom_translate(va);

        if (pa / PAGE_SIZE < page_count)
            mark(pa / PAGE_SIZE, 1, 1);
    }
}

void pmm_init(void)
{
    struct prom_region_t regions[PROM_MAX_REGIONS];
    size_t count = prom_memory_available(regions, PROM_MAX_REGIONS);
    uint64_t top = 0;
    uint64_t bitmap_phys = UINT64_MAX;
    size_t bitmap_pages;

    for (size_t i = 0; i < count; i++) {
        uint64_t end = regions[i].base + regions[i].size;

        kprintf("pmm: available %016lx-%016lx\n", regions[i].base, end);
        if (end > top)
            top = end;
    }
    page_count = top / PAGE_SIZE;
    bitmap_pages = pages_for((page_count + 7) / 8);

    /* The bitmap goes at the end of the highest region big enough. */
    for (size_t i = count; i-- > 0 && bitmap_phys == UINT64_MAX;) {
        uint64_t base = regions[i].base;
        uint64_t end = (regions[i].base + regions[i].size) & ~(PAGE_SIZE - 1);
        uint64_t len = bitmap_pages * PAGE_SIZE;

        if (base + len <= end && !overlaps_kernel(end - len, len))
            bitmap_phys = end - len;
    }
    if (bitmap_phys == UINT64_MAX)
        panic("pmm: no room for the page bitmap");

    bitmap = phys_to_virt(bitmap_phys);
    memset(bitmap, 0xff, bitmap_pages * PAGE_SIZE);
    for (size_t i = 0; i < count; i++) {
        /* Only whole pages inside the region. */
        uint64_t first = pages_for(regions[i].base);
        uint64_t last = (regions[i].base + regions[i].size) / PAGE_SIZE;

        if (last > first)
            mark(first, last - first, 0);
    }
    mark(0, 1, 1);  /* so 0 can mean failure */
    mark(bitmap_phys / PAGE_SIZE, bitmap_pages, 1);
    reserve_kernel();

    for (size_t page = 0; page < page_count; page++)
        free_count += !page_used(page);
    kprintf("pmm: %zu MiB free, bitmap at %p\n",
            free_count * PAGE_SIZE >> 20, (void *)bitmap);
}

uint64_t pmm_alloc_pages(size_t count)
{
    uint64_t flags = irq_save();
    uint64_t phys = 0;
    size_t run = 0;

    for (size_t page = search_start; page < page_count; page++) {
        run = page_used(page) ? 0 : run + 1;
        if (run != count)
            continue;

        size_t first = page + 1 - count;

        mark(first, count, 1);
        free_count -= count;
        if (first == search_start)
            search_start = page + 1;
        phys = first * PAGE_SIZE;
        break;
    }
    irq_restore(flags);
    return phys;
}

void pmm_free_pages(uint64_t phys, size_t count)
{
    size_t first = phys / PAGE_SIZE;
    uint64_t flags = irq_save();

    mark(first, count, 0);
    free_count += count;
    if (first < search_start)
        search_start = first;
    irq_restore(flags);
}

size_t pmm_free_count(void)
{
    return free_count;
}
