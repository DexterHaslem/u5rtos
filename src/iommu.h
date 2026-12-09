/* sabre iommu dma (uses DVMA addresses in 32bit pci space)
 * obp virtual-dma (0xc0000000 + 512 MB on ultra5)
 * iommu dmva -> tsb -> phys
 * sabre has no streaming buffer and the IIi caches snoop dma, so no cache flushes
 * needed, excluding non-abp bridge devices (see pca_dma_sync) */
#ifndef IOMMU_H
#define IOMMU_H

#include <stddef.h>
#include <stdint.h>

/* From kmain, after pci_init. Saves OBP's IOMMU setup and installs ours. */
void iommu_init(void);

/* For prom_exit: OBP's TSB and control register back. */
void iommu_restore(void);

/* dvma address of kern (dmap) pointer. panics if out of window */
uint32_t dma_addr(const void *virt);

/* Zeroed, physically contiguous pages; the DVMA address in *dma. */
void *dma_alloc(size_t bytes, uint32_t *dma);
void dma_free(void *virt, size_t bytes);

/* For "lspci": the window and TSB in use. */
void iommu_print(void);

#endif
