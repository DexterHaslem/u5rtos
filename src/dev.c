#include "dev.h"

#include "errno.h"
#include "fb.h"
#include "kprintf.h"
#include "lib.h"
#include "obp.h"

#define MAX_CELLS 96
#define MAX_ADDR_CELLS 4

/* pci phys.hi: n (not relocatable), space code, and the bar's config offset. */
#define PCI_HI_N      0x80000000u
#define PCI_HI_SPACE  0x03000000u
#define PCI_HI_DEVREG 0x00ffffffu

static const char *fmt_cells(char *buf, size_t len, const uint32_t *c, unsigned n)
{
    size_t at = 0;

    buf[0] = '\0';
    for (unsigned i = 0; i < n && at < len; i++)
        at += (size_t)fmt_snprintf(buf + at, len - at, i ? ".%x" : "%x", c[i]);
    return buf;
}

static uint32_t root_node(void)
{
    return prom_peer(0);
}

static void terminate(char *buf, size_t len, int got)
{
    size_t n = got > 0 ? (size_t)got : 0;

    buf[n < len ? n : len - 1] = '\0';
}

void dev_name(uint32_t node, char *buf, size_t len)
{
    terminate(buf, len, prom_getprop(node, "name", buf, len - 1));
}

int dev_has_prop(uint32_t node, const char *prop)
{
    char dummy;

    return prom_getprop(node, prop, &dummy, 0) >= 0;
}

uint32_t dev_prop_u32(uint32_t node, const char *prop, uint32_t fallback)
{
    uint32_t v;

    return prom_getprop(node, prop, &v, sizeof v) == (int)sizeof v ? v : fallback;
}

void dev_path(uint32_t node, char *buf, size_t len)
{
    terminate(buf, len, prom_package_to_path(node, buf, len - 1));
}

static int walk(uint32_t node, const char *name,
                int (*fn)(uint32_t node, void *ctx), void *ctx)
{
    for (; node && node != UINT32_MAX; node = prom_peer(node)) {
        char here[DEV_NAME_MAX];

        dev_name(node, here, sizeof here);
        if (strcmp(here, name) == 0 && fn(node, ctx))
            return 1;
        if (walk(prom_child(node), name, fn, ctx))
            return 1;
    }
    return 0;
}

void dev_for_each(const char *name, int (*fn)(uint32_t node, void *ctx), void *ctx)
{
    walk(root_node(), name, fn, ctx);
}

static int cells(uint32_t node, const char *prop, uint32_t *buf, int max)
{
    int len = prom_getprop(node, prop, buf, (size_t)max * 4);

    if (len < 0)
        return -1;
    if (len > max * 4)
        len = max * 4;
    return len / 4;
}

static unsigned addr_cells(uint32_t node)
{
    return dev_prop_u32(node, "#address-cells", 2);
}

static unsigned size_cells(uint32_t node)
{
    return dev_prop_u32(node, "#size-cells", 1);
}

static uint64_t low64(const uint32_t *c, unsigned n)
{
    if (n == 0)
        return 0;
    if (n == 1)
        return c[0];
    return (uint64_t)c[n - 2] << 32 | c[n - 1];
}

static void set_low64(uint32_t *c, unsigned n, uint64_t v)
{
    if (n == 1) {
        c[0] = (uint32_t)v;
    } else if (n >= 2) {
        c[n - 2] = (uint32_t)(v >> 32);
        c[n - 1] = (uint32_t)v;
    }
}

static int same_space(const uint32_t *a, const uint32_t *b, unsigned na)
{
    if (na == 3)
        return !((a[0] ^ b[0]) & PCI_HI_SPACE);
    for (unsigned i = 0; i + 1 < na; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static int translate_up(uint32_t bus, uint32_t *addr, unsigned na, unsigned pna)
{
    static uint32_t ranges[MAX_CELLS];
    unsigned ns = size_cells(bus);
    unsigned entry = na + pna + ns;
    int n = cells(bus, "ranges", ranges, MAX_CELLS);

    if (n <= 0)
        return na == pna ? E_OK : E_NODEV;
    if (na > MAX_ADDR_CELLS || pna > MAX_ADDR_CELLS || ns > 2)
        return E_NODEV;

    unsigned the_na = na > 2 ? 2 : na;
    uint64_t offset = low64(addr + na - the_na, the_na);

    for (unsigned i = 0; i + entry <= (unsigned)n; i += entry) {
        const uint32_t *child = &ranges[i];
        const uint32_t *parent = &ranges[i + na];
        uint64_t base = low64(child + na - the_na, the_na);
        uint64_t size = low64(&ranges[i + na + pna], ns);

        if (!same_space(addr, child, na) || offset < base || offset - base >= size)
            continue;
        uint32_t out[MAX_ADDR_CELLS];

        memcpy(out, parent, pna * 4);
        set_low64(out + pna - (pna > 2 ? 2 : pna), pna > 2 ? 2 : pna,
                  low64(parent + pna - (pna > 2 ? 2 : pna), pna > 2 ? 2 : pna) +
                      (offset - base));
        memcpy(addr, out, pna * 4);
        return E_OK;
    }
    return E_NODEV;
}

static int resolve_bar(uint32_t dev, uint32_t *addr)
{
    static uint32_t assigned[MAX_CELLS];
    int n;

    if ((addr[0] & PCI_HI_N) || !(addr[0] & 0xff))
        return E_OK;
    n = cells(dev, "assigned-addresses", assigned, MAX_CELLS);
    for (int i = 0; i + 5 <= n; i += 5) {
        if ((assigned[i] & PCI_HI_DEVREG) != (addr[0] & PCI_HI_DEVREG))
            continue;
        addr[0] = assigned[i] | PCI_HI_N;
        set_low64(addr, 3, low64(addr, 3) + low64(&assigned[i], 3));
        return E_OK;
    }
    return E_NODEV;
}

int dev_reg(uint32_t node, unsigned index, uint64_t *phys, uint64_t *size)
{
    static uint32_t reg[MAX_CELLS];
    uint32_t bus = prom_parent(node);
    unsigned na = addr_cells(bus);
    unsigned ns = size_cells(bus);
    uint32_t addr[MAX_ADDR_CELLS];
    int n = cells(node, "reg", reg, MAX_CELLS);

    if (na == 0 || na > MAX_ADDR_CELLS || ns > 2 ||
        n < 0 || (index + 1) * (na + ns) > (unsigned)n)
        return E_NODEV;
    memcpy(addr, &reg[index * (na + ns)], na * 4);
    *size = low64(&reg[index * (na + ns) + na], ns);

    char name[DEV_NAME_MAX], cbuf[64];

    dev_name(node, name, sizeof name);
    kdebug("dev: %s reg[%u] %s size %lx\n", name, index,
           fmt_cells(cbuf, sizeof cbuf, addr, na), *size);

    if (na == 3 && !(addr[0] & PCI_HI_SPACE)) {
        set_low64(addr, 3, low64(addr, 3) + (addr[0] & PCI_HI_DEVREG));
        addr[0] &= ~PCI_HI_DEVREG;
    } else if (na == 3 && !(addr[0] & PCI_HI_N) && (addr[0] & 0xff)) {
        if (resolve_bar(node, addr) != E_OK) {
            kdebug("dev:   BAR %x not in assigned-addresses\n", addr[0] & 0xff);
            return E_NODEV;
        }
        kdebug("dev:   BAR -> %s\n", fmt_cells(cbuf, sizeof cbuf, addr, na));
    }

    for (uint32_t up; (up = prom_parent(bus)) != 0; bus = up) {
        unsigned pna = addr_cells(up);

        dev_name(bus, name, sizeof name);
        if (translate_up(bus, addr, na, pna) != E_OK) {
            kdebug("dev:   %s: no range covers it\n", name);
            return E_NODEV;
        }
        kdebug("dev:   via %s -> %s\n", name, fmt_cells(cbuf, sizeof cbuf, addr, pna));
        if (pna == 3 && !(addr[0] & PCI_HI_N) && (addr[0] & 0xff)) {
            if (resolve_bar(bus, addr) != E_OK) {
                kdebug("dev:   %s: BAR %x not in assigned-addresses\n", name,
                       addr[0] & 0xff);
                return E_NODEV;
            }
            kdebug("dev:   %s BAR -> %s\n", name, fmt_cells(cbuf, sizeof cbuf, addr, pna));
        }
        na = pna;
    }
    *phys = low64(addr, na > 2 ? 2 : na);
    kdebug("dev:   = phys %lx\n", *phys);
    return E_OK;
}

static int is_host_bridge(uint32_t node)
{
    return prom_parent(node) == root_node();
}

int dev_ino_index(uint32_t node, unsigned index, unsigned *ino)
{
    static uint32_t map[MAX_CELLS], mask[MAX_ADDR_CELLS + 1], reg[MAX_ADDR_CELLS];
    static uint32_t intrs[16];
    uint32_t intr;

    char name[DEV_NAME_MAX], busname[DEV_NAME_MAX];

    if (index >= ARRAY_SIZE(intrs) ||
        cells(node, "interrupts", intrs, ARRAY_SIZE(intrs)) <= (int)index)
        return E_NODEV;
    intr = intrs[index];
    dev_name(node, name, sizeof name);
    kdebug("dev: %s interrupts %x\n", name, intr);

    for (int depth = 0; depth < 8; depth++) {
        uint32_t bus = prom_parent(node);
        unsigned na;
        int n;

        if (!bus)
            return E_NODEV;
        if (is_host_bridge(node) || (is_host_bridge(bus) && !dev_has_prop(bus, "interrupt-map"))) {
            *ino = intr & 0x3f;
            kdebug("dev:   = INO %x\n", *ino);
            return E_OK;
        }
        n = cells(bus, "interrupt-map", map, MAX_CELLS);
        if (n <= 0) {
            node = bus;
            continue;
        }
        na = addr_cells(bus);
        if (na > MAX_ADDR_CELLS)
            return E_NODEV;
        for (unsigned i = 0; i <= na; i++)
            mask[i] = UINT32_MAX;
        cells(bus, "interrupt-map-mask", mask, (int)na + 1);
        memset(reg, 0, sizeof reg);
        cells(node, "reg", reg, (int)na);

        int found = 0;

        for (unsigned i = 0; i + na + 3 <= (unsigned)n; i += na + 3) {
            unsigned j;

            for (j = 0; j < na; j++)
                if ((reg[j] & mask[j]) != map[i + j])
                    break;
            if (j < na || (intr & mask[na]) != map[i + na])
                continue;
            node = map[i + na + 1];
            intr = map[i + na + 2];
            found = 1;
            break;
        }
        dev_name(bus, busname, sizeof busname);
        if (!found) {
            kdebug("dev:   %s interrupt-map has no entry for it\n", busname);
            return E_NODEV;
        }
        dev_name(node, name, sizeof name);
        kdebug("dev:   %s interrupt-map -> %s %x\n", busname, name, intr);
        if (is_host_bridge(node)) {
            *ino = intr & 0x3f;
            kdebug("dev:   = INO %x\n", *ino);
            return E_OK;
        }
    }
    return E_NODEV;
}

int dev_ino(uint32_t node, unsigned *ino)
{
    return dev_ino_index(node, 0, ino);
}

static void print_tree(uint32_t node, unsigned depth, uint32_t out, uint32_t in)
{
    for (; node && node != UINT32_MAX; node = prom_peer(node)) {
        char name[DEV_NAME_MAX];
        char line[160];
        size_t at;
        uint64_t phys, size;
        unsigned ino;

        dev_name(node, name, sizeof name);
        for (at = 0; at < depth * 2 && at < 40; at++)
            line[at] = ' ';
        at += (size_t)fmt_snprintf(line + at, sizeof line - at, "%s", name);
        if (depth && dev_has_prop(node, "reg") && dev_reg(node, 0, &phys, &size) == E_OK)
            at += (size_t)fmt_snprintf(line + at, sizeof line - at, "  @%lx+%lx", phys, size);
        for (unsigned i = 0; at < sizeof line && dev_ino_index(node, i, &ino) == E_OK; i++)
            at += (size_t)fmt_snprintf(line + at, sizeof line - at, i ? ",%x" : "  INO %x", ino);
        uint32_t vendor = dev_prop_u32(node, "vendor-id", UINT32_MAX);

        if (vendor != UINT32_MAX && at < sizeof line)
            at += (size_t)fmt_snprintf(line + at, sizeof line - at, "  %04x:%04x", vendor,
                                       dev_prop_u32(node, "device-id", 0));
        for (struct fb_t *fb = fb_next(nullptr); fb; fb = fb->next)
            if (fb->node == node && at < sizeof line)
                at += (size_t)fmt_snprintf(line + at, sizeof line - at, "  [%s]", fb->name);
        if (node == out && at < sizeof line)
            at += (size_t)fmt_snprintf(line + at, sizeof line - at, "  [obp out]");
        if (node == in && at < sizeof line)
            at += (size_t)fmt_snprintf(line + at, sizeof line - at, "  [obp in]");
        kprintf("%s\n", line);
        print_tree(prom_child(node), depth + 1, out, in);
    }
}

void dev_print_tree(void)
{
    print_tree(root_node(), 0, prom_stdout_package(), prom_stdin_package());
}
