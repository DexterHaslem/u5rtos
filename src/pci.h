#ifndef PCI_H
#define PCI_H

#include <stdint.h>

#define PCI_VENDOR_SUN 0x108e
#define PCI_DEVICE_SABRE 0xa000 /* 0xa001 on hummingbird (iie) */
#define PCI_DEVICE_SIMBA 0x5000

/* config space offsets. */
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
    uint32_t node;
    uint64_t bar_phys[PCI_BAR_COUNT]; /* cpu physical, 0 if unassigned */
    uint64_t bar_size[PCI_BAR_COUNT];
    uint8_t bar_space[PCI_BAR_COUNT]; /* enum pci_space_t */
    unsigned ino;
    int has_ino;
    int needs_wsync;
    struct pci_dev_t *parent;       /* the bridge it is behind; 0 for sabre */
    struct pci_dev_t *next;         /* in bus/dev/fn order */
};

void pci_init(void);

uint64_t pci_sabre_regs(void);
uint64_t pci_pio_errors(void);

uint8_t pci_cfg_read8(struct pci_dev_t *d, unsigned off);
uint16_t pci_cfg_read16(struct pci_dev_t *d, unsigned off);
uint32_t pci_cfg_read32(struct pci_dev_t *d, unsigned off);
void pci_cfg_write8(struct pci_dev_t *d, unsigned off, uint8_t v);
void pci_cfg_write16(struct pci_dev_t *d, unsigned off, uint16_t v);
void pci_cfg_write32(struct pci_dev_t *d, unsigned off, uint32_t v);

struct pci_dev_t *pci_find(uint16_t vendor, uint16_t device, struct pci_dev_t *from);
struct pci_dev_t *pci_find_class(uint16_t class_code, struct pci_dev_t *from);
struct pci_dev_t *pci_next(struct pci_dev_t *from);
struct pci_dev_t *pci_find_node(uint32_t node);

void pci_enable(struct pci_dev_t *d, int bus_master);

void pci_disable_master(struct pci_dev_t *d);

void pci_dma_sync(struct pci_dev_t *d);

void pci_print(void);

#endif
