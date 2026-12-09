/*
 * PCI on the Ultra 5: Sabre, the IIi's built-in host bridge, is bus 0
 * device 0. Behind it are two APB ("Simba") PCI-PCI bridges, bus 0
 * device 1 functions 0 and 1, and everything else sits behind those:
 * EBus, hme, the CMD646 IDE and the Mach64 on a real Ultra 5; EBus, VGA,
 * a NIC and the CMD646 in QEMU.
 *
 * OBP has already numbered the buses, assigned every BAR and made a node
 * for every function it found. pci_init keeps all of that: it builds the
 * list from OBP's nodes (bus/dev/fn from each node's "reg"), reads each
 * function's header from config space, and takes BAR addresses and the
 * INO from the node (dev_reg, dev_ino). Nothing is renumbered or moved,
 * and empty slots are never probed: on real Sabre a config read that
 * master-aborts traps the CPU.
 *
 * Config space is little-endian; the accessors here return values as
 * they are in the PCI spec, no swapping needed.
 */
#ifndef PCI_H
#define PCI_H

#include <stdint.h>

#define PCI_VENDOR_SUN 0x108e
#define PCI_DEVICE_SABRE 0xa000 /* 0xa001 on Hummingbird (IIe) */
#define PCI_DEVICE_SIMBA 0x5000

/* Config space offsets. */
#define PCI_VENDOR_ID     0x00
#define PCI_DEVICE_ID     0x02
#define PCI_COMMAND       0x04
#define PCI_STATUS        0x06
#define PCI_CLASS_REV     0x08
#define PCI_LATENCY       0x0d
#define PCI_HEADER_TYPE   0x0e
#define PCI_BAR0          0x10
#define PCI_SECONDARY_BUS 0x19 /* bridges (header type 1) */
#define PCI_SUBORD_BUS    0x1a
#define PCI_INTERRUPT_PIN 0x3d

#define PCI_COMMAND_IO     0x0001
#define PCI_COMMAND_MEMORY 0x0002
#define PCI_COMMAND_MASTER 0x0004

#define PCI_BAR_COUNT 6

enum pci_space_t {
    PCI_SPACE_NONE = 0,
    PCI_SPACE_IO,
    PCI_SPACE_MEM32,
    PCI_SPACE_MEM64
};

struct pci_dev_t {
    uint8_t bus, dev, fn;
    uint8_t header_type;            /* without the multi-function bit */
    uint16_t vendor, device;
    uint32_t class_rev;             /* class << 8 | revision */
    uint32_t node;                  /* OBP node */
    uint64_t bar_phys[PCI_BAR_COUNT]; /* CPU physical, 0 if unassigned */
    uint64_t bar_size[PCI_BAR_COUNT];
    uint8_t bar_space[PCI_BAR_COUNT]; /* enum pci_space_t */
    unsigned ino;
    int has_ino;
    /*
     * Sits behind a PCI-PCI bridge other than APB (a bridge on a plug-in
     * card): DMA it wrote may still be in that bridge when its interrupt
     * arrives. Call pci_dma_sync first. Nothing on an Ultra 5's own
     * board needs it.
     */
    int needs_wsync;
    struct pci_dev_t *parent;       /* the bridge it is behind; 0 for Sabre */
    struct pci_dev_t *next;         /* in bus/dev/fn order */
};

/* From kmain, before drivers_init. */
void pci_init(void);

/* Physical base of Sabre's register block (pci@1f,0 "reg" entry 0). */
uint64_t pci_sabre_regs(void);

uint8_t pci_cfg_read8(struct pci_dev_t *d, unsigned off);
uint16_t pci_cfg_read16(struct pci_dev_t *d, unsigned off);
uint32_t pci_cfg_read32(struct pci_dev_t *d, unsigned off);
void pci_cfg_write8(struct pci_dev_t *d, unsigned off, uint8_t v);
void pci_cfg_write16(struct pci_dev_t *d, unsigned off, uint16_t v);
void pci_cfg_write32(struct pci_dev_t *d, unsigned off, uint32_t v);

/* The first function after from (nullptr: from the start) that matches. */
struct pci_dev_t *pci_find(uint16_t vendor, uint16_t device, struct pci_dev_t *from);
/* class is the 16-bit base class and subclass, e.g. 0x0101 for IDE. */
struct pci_dev_t *pci_find_class(uint16_t class_code, struct pci_dev_t *from);
/* Every function in turn: pci_next(nullptr) is the first (Sabre). */
struct pci_dev_t *pci_next(struct pci_dev_t *from);
/* The function whose OBP node is node, or nullptr. */
struct pci_dev_t *pci_find_node(uint32_t node);

/*
 * Turns on decoding for the spaces its BARs use, and bus mastering if
 * bus_master is set (needed for DMA).
 */
void pci_enable(struct pci_dev_t *d, int bus_master);

/* Turns bus mastering off (before the IOMMU changes under it). */
void pci_disable_master(struct pci_dev_t *d);

/*
 * Makes DMA the device has written visible to the CPU: a no-op unless
 * needs_wsync. Call at the top of the device's interrupt handler.
 */
void pci_dma_sync(struct pci_dev_t *d);

/* Every function, one line each, then its BARs ("lspci"). */
void pci_print(void);

#endif
