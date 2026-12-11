#ifndef MMU_H
#define MMU_H

#include <stdint.h>

#include "asm.h"

#define PAGE_SIZE 8192UL
#define DMAP_BASE 0xfffff80000000000UL
#define IOMAP_BASE ((uint64_t)IOMAP_BASE_HI << 32)
#define IOMAP_PAGE (4UL << 20)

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

void mmu_init(void);

enum mmu_io_t {
    MMU_IO_MEMORY,      /* uncached, e clear: stores may merge (framebuffers) */
    MMU_IO_REGISTERS,   /* uncached, e set: every access happens, in order */
    MMU_IO_REGISTERS_LE /* the same, ie set: plain loads and stores are little-endian */
};

void *mmu_map_io(uint64_t phys, uint64_t size, enum mmu_io_t kind);

#endif
