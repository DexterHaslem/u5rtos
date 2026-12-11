#ifndef IOMMU_H
#define IOMMU_H

#include <stddef.h>
#include <stdint.h>

void iommu_init(void);

void iommu_restore(void);

/* dvma address of a dmap buffer (pmm/kmalloc memory, not a task stack); panics if out of window */
uint32_t dma_addr(const void *virt, size_t len);

void *dma_alloc(size_t bytes, uint32_t *dma);
void dma_free(void *virt, size_t bytes);

void iommu_print(void);

#endif
