#ifndef PMM_H
#define PMM_H

#include <stddef.h>
#include <stdint.h>

/* Takes every page of OBP's /memory "available" list. */
void pmm_init(void);

/* Returns the physical address of a contiguous run, or 0 when out of memory. */
uint64_t pmm_alloc_pages(size_t count);
void pmm_free_pages(uint64_t phys, size_t count);

size_t pmm_free_count(void);

#endif
