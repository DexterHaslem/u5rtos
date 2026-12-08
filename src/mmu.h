/*
 * Memory map, as simple as the IIi allows:
 *
 *  - The kernel image stays where OBP loaded it, at 0x400000, through OBP's
 *    own translations. mmu_init locks every page of it into the TLBs, so
 *    it never misses once OBP's miss handlers are gone.
 *  - All of physical memory is at DMAP_BASE + phys, mapped on demand by the
 *    miss handler in trap.S with 4MB pages. Page allocations, task stacks
 *    and the heap all live there.
 *  - Device registers are reached by physical address with the bypass ASI
 *    (phys_read/phys_write in cpu.h), never mapped.
 */
#ifndef MMU_H
#define MMU_H

#include <stdint.h>

#include "asm.h"

#define PAGE_SIZE 8192UL
#define DMAP_BASE 0xfffff80000000000UL

#define TTE_V        (1UL << 63)
#define TTE_PA_MASK  0x000001ffffffe000UL

static inline void *phys_to_virt(uint64_t phys)
{
    return (void *)(DMAP_BASE + phys);
}

static inline uint64_t virt_to_phys(const void *virt)
{
    return (uint64_t)virt - DMAP_BASE;
}

static inline uint64_t pages_for(uint64_t bytes)
{
    return (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
}

/* Locks the kernel image into the TLBs. Call before trap_init. */
void mmu_init(void);

#endif
