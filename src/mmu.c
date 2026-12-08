#include "mmu.h"

#include "kprintf.h"
#include "obp.h"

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
