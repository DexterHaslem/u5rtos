#ifndef PMM_H
#define PMM_H

#include <stddef.h>
#include <stdint.h>

void pmm_init(void);

uint64_t pmm_alloc_pages(size_t count);
void pmm_free_pages(uint64_t phys, size_t count);

size_t pmm_free_count(void);

#endif
