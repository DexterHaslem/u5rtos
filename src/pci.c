#include "pci.h"

#include "cpu.h"
#include "dev.h"
#include "errno.h"
#include "kmalloc.h"
#include "kprintf.h"
#include "lib.h"
#include "obp.h"

/* sabre registers used here (offsets from its register block). */
#define SABRE_WRSYNC  0x1c20
#define SABRE_PIOAFSR 0x2010

/* pci phys.hi in "reg" and "assigned-addresses": npt000ss bbbbbbbb dddddfff rrrrrrrr */
#define PHYS_HI_SPACE(hi) (((hi) >> 24) & 3)
#define PHYS_HI_BUS(hi)   (((hi) >> 16) & 0xff)
#define PHYS_HI_DEV(hi)   (((hi) >> 11) & 0x1f)
#define PHYS_HI_FN(hi)    (((hi) >> 8) & 7)
#define PHYS_HI_REG(hi)   ((hi) & 0xff)

#define MAX_REG_CELLS 64

static uint32_t sabre_node;
static uint64_t sabre_regs;
static uint64_t cfg_base;
static struct pci_dev_t *devices;

uint64_t pci_sabre_regs(void)
{
    return sabre_regs;
}

static uint64_t cfg_addr(unsigned bus, unsigned dev, unsigned fn, unsigned off)
{
    return cfg_base | (uint64_t)bus << 16 | dev << 11 | fn << 8 | (off & 0xff);
}

/* sabres header (bus0 dev0) answers 16-bit accesses below offset 8 and 8-bit ones above it */
static int is_host(struct pci_dev_t *d)
{
    return d->bus == 0 && d->dev == 0;
}

static uint16_t host_read16(uint64_t a, unsigned off)
{
    if (off < 8)
        return phys_read16_le(a);
    return phys_read8_le(a) | (uint16_t)phys_read8_le(a + 1) << 8;
}

uint8_t pci_cfg_read8(struct pci_dev_t *d, unsigned off)
{
    uint64_t a = cfg_addr(d->bus, d->dev, d->fn, off);

    if (is_host(d) && off < 8) {
        uint16_t w = phys_read16_le(a & ~1UL);

        return off & 1 ? w >> 8 : w & 0xff;
    }
    return phys_read8_le(a);
}

uint16_t pci_cfg_read16(struct pci_dev_t *d, unsigned off)
{
    uint64_t a = cfg_addr(d->bus, d->dev, d->fn, off & ~1u);

    if (is_host(d))
        return host_read16(a, off);
    return phys_read16_le(a);
}

uint32_t pci_cfg_read32(struct pci_dev_t *d, unsigned off)
{
    uint64_t a = cfg_addr(d->bus, d->dev, d->fn, off & ~3u);

    if (is_host(d))
        return host_read16(a, off & ~3u) | (uint32_t)host_read16(a + 2, (off & ~3u) + 2) << 16;
    return phys_read32_le(a);
}

void pci_cfg_write8(struct pci_dev_t *d, unsigned off, uint8_t v)
{
    uint64_t a = cfg_addr(d->bus, d->dev, d->fn, off);

    if (is_host(d) && off < 8) {
        uint16_t w = phys_read16_le(a & ~1UL);

        w = off & 1 ? (w & 0x00ff) | (uint16_t)v << 8 : (w & 0xff00) | v;
        phys_write16_le(a & ~1UL, w);
        return;
    }
    phys_write8_le(a, v);
}

void pci_cfg_write16(struct pci_dev_t *d, unsigned off, uint16_t v)
{
    uint64_t a = cfg_addr(d->bus, d->dev, d->fn, off & ~1u);

    if (is_host(d) && off >= 8) {
        phys_write8_le(a, v & 0xff);
        phys_write8_le(a + 1, v >> 8);
        return;
    }
    phys_write16_le(a, v);
}

void pci_cfg_write32(struct pci_dev_t *d, unsigned off, uint32_t v)
{
    if (is_host(d)) {
        pci_cfg_write16(d, off & ~3u, v & 0xffff);
        pci_cfg_write16(d, (off & ~3u) + 2, v >> 16);
        return;
    }
    phys_write32_le(cfg_addr(d->bus, d->dev, d->fn, off & ~3u), v);
}

static int reg_index_for(uint32_t node, unsigned reg)
{
    static uint32_t cells[MAX_REG_CELLS];
    int len = prom_getprop(node, "reg", cells, sizeof cells);

    if (len > (int)sizeof cells)
        len = sizeof cells;
    for (int i = 0; (i + 1) * 5 <= len / 4; i++)
        if (PHYS_HI_REG(cells[i * 5]) == reg)
            return i;
    return -1;
}

/* bars as obp assigned (assigned-addresses, reg for the bar), translate w dev_reg for cpu phys */
static void read_bars(struct pci_dev_t *d)
{
    static uint32_t cells[MAX_REG_CELLS];
    int len = prom_getprop(d->node, "assigned-addresses", cells, sizeof cells);

    if (len > (int)sizeof cells)
        len = sizeof cells;
    for (int i = 0; (i + 1) * 5 <= len / 4; i++) {
        const uint32_t *e = &cells[i * 5];
        unsigned reg = PHYS_HI_REG(e[0]);
        int bar, index;
        uint64_t phys, size;

        if (reg < PCI_BAR0 || reg >= PCI_BAR0 + 4 * PCI_BAR_COUNT || (reg & 3))
            continue;               /* the expansion rom, or odd */
        bar = (int)(reg - PCI_BAR0) / 4;
        d->bar_space[bar] = (uint8_t)PHYS_HI_SPACE(e[0]);
        d->bar_size[bar] = (uint64_t)e[3] << 32 | e[4];
        index = reg_index_for(d->node, reg);
        if (index >= 0 && dev_reg(d->node, (unsigned)index, &phys, &size) == E_OK)
            d->bar_phys[bar] = phys;
    }
}

static int is_apb_or_sabre(const struct pci_dev_t *d)
{
    return d->vendor == PCI_VENDOR_SUN &&
           (d->device == PCI_DEVICE_SIMBA || d->device == PCI_DEVICE_SABRE ||
            d->device == PCI_DEVICE_SABRE + 1);
}

static void insert_sorted(struct pci_dev_t *d)
{
    struct pci_dev_t **at = &devices;
    unsigned key = (unsigned)d->bus << 8 | d->dev << 3 | d->fn;

    while (*at && ((unsigned)(*at)->bus << 8 | (*at)->dev << 3 | (*at)->fn) < key)
        at = &(*at)->next;
    d->next = *at;
    *at = d;
}

static struct pci_dev_t *add_function(uint32_t node, unsigned bus, unsigned dev,
                                      unsigned fn, struct pci_dev_t *parent)
{
    struct pci_dev_t probe = { .bus = (uint8_t)bus, .dev = (uint8_t)dev, .fn = (uint8_t)fn };
    uint32_t id = pci_cfg_read32(&probe, PCI_VENDOR_ID);
    char path[96];

    dev_path(node, path, sizeof path);
    if ((id & 0xffff) == 0xffff || (id & 0xffff) == 0) {
        kprintf("pci: %02x:%02x.%u (%s) does not answer\n", bus, dev, fn, path);
        return nullptr;
    }

    struct pci_dev_t* d = kzalloc(sizeof *d);
    if (!d)
        panic("pci: out of memory");

    *d = probe;
    d->vendor = id & 0xffff;
    d->device = id >> 16;
    d->class_rev = pci_cfg_read32(d, PCI_CLASS_REV);
    d->header_type = pci_cfg_read8(d, PCI_HEADER_TYPE) & 0x7f;
    d->node = node;
    d->parent = parent;
    d->needs_wsync = parent && !is_apb_or_sabre(parent);
    if (dev_has_prop(node, "interrupts") && dev_ino(node, &d->ino) == E_OK)
        d->has_ino = 1;
    read_bars(d);
    insert_sorted(d);
    kdebug("pci: %02x:%02x.%u %04x:%04x class %06x %s\n", bus, dev, fn,
           d->vendor, d->device, d->class_rev >> 8, path);
    return d;
}

static int is_pci_bus_node(uint32_t node)
{
    char type[16];
    const int n = prom_getprop(node, "device_type", type, sizeof type - 1);
    type[n > 0 ? n : 0] = '\0';
    return strcmp(type, "pci") == 0;
}

static void scan_bus_node(uint32_t bus_node, struct pci_dev_t *bridge)
{
    for (uint32_t node = prom_child(bus_node); node && node != UINT32_MAX;
         node = prom_peer(node)) {
        uint32_t hi;
        struct pci_dev_t *d;

        if (prom_getprop(node, "reg", &hi, sizeof hi) < (int)sizeof hi)
            continue;
        d = add_function(node, PHYS_HI_BUS(hi), PHYS_HI_DEV(hi), PHYS_HI_FN(hi), bridge);
        if (d && d->header_type == 1 && is_pci_bus_node(node))
            scan_bus_node(node, d);
    }
}

static int find_sabre(uint32_t node, void *ctx)
{
    uint32_t *out = ctx;

    if (prom_parent(node) != prom_peer(0) || !is_pci_bus_node(node))
        return 0;
    *out = node;
    return 1;
}

/* config read that is left unanswered leaves a master abort in pio afsr, write one to clear */
uint64_t pci_pio_errors(void)
{
    uint64_t afsr;

    if (!sabre_regs)
        return 0;
    afsr = phys_read64(sabre_regs + SABRE_PIOAFSR);
    if (!(afsr >> 56))
        return 0;
    phys_write64(sabre_regs + SABRE_PIOAFSR, afsr);
    return afsr;
}

static void clear_pio_errors(void)
{
    uint64_t afsr = pci_pio_errors();

    if (afsr)
        kprintf("pci: PIO AFSR %lx after the scan, cleared\n", afsr);
}

void pci_init(void)
{
    uint64_t size;
    struct pci_dev_t *host;
    unsigned count = 0;

    dev_for_each("pci", find_sabre, &sabre_node);
    if (!sabre_node) {
        kprintf("pci: no host bridge in the device tree\n");
        return;
    }
    if (dev_reg(sabre_node, 0, &sabre_regs, &size) != E_OK ||
        dev_reg(sabre_node, 1, &cfg_base, &size) != E_OK) {
        kprintf("pci: host bridge has no register or config space\n");
        sabre_node = 0;
        return;
    }

    host = add_function(sabre_node, 0, 0, 0, nullptr);
    scan_bus_node(sabre_node, host);
    clear_pio_errors();

    for (struct pci_dev_t *d = devices; d; d = d->next)
        count++;
    kprintf("pci: Sabre regs %lx, config %lx, %u functions\n", sabre_regs, cfg_base, count);
}

struct pci_dev_t *pci_find(uint16_t vendor, uint16_t device, struct pci_dev_t *from)
{
    for (struct pci_dev_t *d = from ? from->next : devices; d; d = d->next)
        if (d->vendor == vendor && d->device == device)
            return d;
    return nullptr;
}

struct pci_dev_t *pci_find_class(uint16_t class_code, struct pci_dev_t *from)
{
    for (struct pci_dev_t *d = from ? from->next : devices; d; d = d->next)
        if (d->class_rev >> 16 == class_code)
            return d;
    return nullptr;
}

struct pci_dev_t *pci_next(struct pci_dev_t *from)
{
    return from ? from->next : devices;
}

struct pci_dev_t *pci_find_node(uint32_t node)
{
    for (struct pci_dev_t *d = devices; d; d = d->next)
        if (d->node == node)
            return d;
    return nullptr;
}

void pci_enable(struct pci_dev_t *d, int bus_master)
{
    uint16_t cmd = pci_cfg_read16(d, PCI_COMMAND);

    for (int i = 0; i < PCI_BAR_COUNT; i++) {
        if (d->bar_space[i] == PCI_SPACE_IO)
            cmd |= PCI_COMMAND_IO;
        else if (d->bar_space[i] != PCI_SPACE_NONE)
            cmd |= PCI_COMMAND_MEMORY;
    }
    if (bus_master)
        cmd |= PCI_COMMAND_MASTER;
    pci_cfg_write16(d, PCI_COMMAND, cmd);
}

void pci_disable_master(struct pci_dev_t *d)
{
    pci_cfg_write16(d, PCI_COMMAND, pci_cfg_read16(d, PCI_COMMAND) & ~PCI_COMMAND_MASTER);
}

/* config rad on far side of non-apb bridge pushes its posted writes up to
 * apb, reading of write-sync reg drains apb and sabre into memory */
void pci_dma_sync(struct pci_dev_t *d)
{
    if (!d->needs_wsync)
        return;
    __asm__ volatile("membar #Sync" : : : "memory");
    (void)phys_read16_le(cfg_addr(d->bus, d->dev, d->fn, 0));
    __asm__ volatile("membar #Sync" : : : "memory");
    (void)phys_read64(sabre_regs + SABRE_WRSYNC);
}

static const char *class_name(uint32_t class_rev)
{
    static const struct { uint16_t code; const char *name; } names[] = {
        { 0x0100, "SCSI" },         { 0x0101, "IDE" },
        { 0x0200, "Ethernet" },     { 0x0280, "network" },
        { 0x0300, "VGA" },          { 0x0380, "display" },
        { 0x0401, "audio" },        { 0x0600, "host bridge" },
        { 0x0601, "ISA bridge" },   { 0x0604, "PCI bridge" },
        { 0x0680, "bridge" },       { 0x0c03, "USB" },
    };

    for (unsigned i = 0; i < ARRAY_SIZE(names); i++)
        if (names[i].code == class_rev >> 16)
            return names[i].name;
    return "?";
}

static const char *space_name(uint8_t space)
{
    return space == PCI_SPACE_IO ? "io" : space == PCI_SPACE_MEM64 ? "mem64" : "mem";
}

void pci_print(void)
{
    if (!devices) {
        kprintf("no PCI functions\n");
        return;
    }
    for (struct pci_dev_t *d = devices; d; d = d->next) {
        char path[96];
        char line[64];
        uint16_t cmd = pci_cfg_read16(d, PCI_COMMAND);

        dev_path(d->node, path, sizeof path);
        line[0] = '\0';
        if (d->has_ino)
            fmt_snprintf(line, sizeof line, "  INO %x", d->ino);
        kprintf("%02x:%02x.%u %04x:%04x %04x %s%s%s%s%s  %s%s\n", d->bus, d->dev, d->fn,
                d->vendor, d->device, d->class_rev >> 16, class_name(d->class_rev),
                cmd & PCI_COMMAND_IO ? " I" : "", cmd & PCI_COMMAND_MEMORY ? " M" : "",
                cmd & PCI_COMMAND_MASTER ? " B" : "", line, path,
                d->needs_wsync ? "  (wsync)" : "");
        if (d->header_type == 1)
            kprintf("    buses %02x-%02x\n", pci_cfg_read8(d, PCI_SECONDARY_BUS),
                    pci_cfg_read8(d, PCI_SUBORD_BUS));
        for (int i = 0; i < PCI_BAR_COUNT; i++)
            if (d->bar_space[i] != PCI_SPACE_NONE)
                kprintf("    BAR%d %s %lx+%lx\n", i, space_name(d->bar_space[i]),
                        d->bar_phys[i], d->bar_size[i]);
    }
}
