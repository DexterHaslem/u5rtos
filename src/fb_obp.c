#include "driver.h"
#include "dev.h"
#include "errno.h"
#include "fb.h"
#include "kprintf.h"
#include "lib.h"
#include "mmu.h"
#include "obp.h"
#include "pci.h"

static const struct {
    uint16_t vendor, device;
    const char *driver;
} native[] = {
    { 0x1234, 0x1111, "qemu-vga" },
};

static struct fb_t fb;
static uint32_t ihandle;        /* an open instance, for color! */

static int is_display(uint32_t node)
{
    char type[16] = { 0 };

    if (!node || node == UINT32_MAX)
        return 0;
    prom_getprop(node, "device_type", type, sizeof type - 1);
    return strcmp(type, "display") == 0;
}

static uint32_t find_display(uint32_t node)
{
    for (; node && node != UINT32_MAX; node = prom_peer(node)) {
        if (is_display(node))
            return node;
        uint32_t found = find_display(prom_child(node));

        if (found)
            return found;
    }
    return 0;
}

static uint32_t find_screen(const char **how)
{
    uint32_t node = prom_stdout_package();
    char dev[64] = { 0 };

    *how = "stdout";
    if (is_display(node))
        return node;
    *how = "output-device";
    prom_getprop(prom_finddevice("/options"), "output-device", dev, sizeof dev - 1);
    node = dev[0] ? prom_finddevice(dev) : 0;
    if (is_display(node))
        return node;
    *how = "screen alias";
    node = prom_finddevice("screen");
    if (is_display(node))
        return node;
    *how = "tree";
    return find_display(prom_child(prom_finddevice("/")));
}

/* color! ( r g b index -- ), so index goes on top */
static void obp_fb_set_palette(struct fb_t *f, unsigned first, unsigned count,
                               const uint8_t *rgb)
{
    static int failed;

    for (unsigned i = 0; i < count && !failed; i++, rgb += 3) {
        uint64_t in[4] = { first + i, rgb[2], rgb[1], rgb[0] };

        if (prom_call_method(ihandle, "color!", 4, in, 0, nullptr) != 0) {
            kprintf("obp-fb: color! failed, keeping obp's palette\n");
            failed = 1;
        }
    }
}

/* color@ ( index -- r g b ): did color! take? if not, use obp's ink and paper */
static void check_palette(void)
{
    unsigned i = FB_BASE16_FIRST + 7;
    uint64_t in[1] = { i }, out[3] = { 0 };

    if (prom_call_method(ihandle, "color@", 1, in, 3, out) != 0) {
        kprintf("obp-fb: no color@, can't check the palette (fbcon=mono if text is invisible)\n");
        return;
    }
    kprintf("obp-fb: color %u = %lx %lx %lx\n", i, out[2], out[1], out[0]);
    if ((out[2] & 0xff) != 0xaa || (out[1] & 0xff) != 0xaa || (out[0] & 0xff) != 0xaa) {
        kprintf("obp-fb: color! didn't take, mono\n");
        fb.mono = 1;
    }
}

static const struct fb_ops_t obp_fb_ops = {
    .set_palette = obp_fb_set_palette,
};

static uint64_t phys_from_address(uint32_t node)
{
    uint32_t cells[2];
    int len = prom_getprop(node, "address", cells, sizeof cells);
    uint64_t va;

    if (len == 4)
        va = cells[0];
    else if (len == 8)
        va = (uint64_t)cells[0] << 32 | cells[1];
    else
        return 0;
    if (!va)
        return 0;
    uint64_t pa = prom_translate(va);

    kprintf("obp-fb: address %lx -> phys %lx\n", va, pa);
    return pa == UINT64_MAX ? 0 : pa;
}

static uint64_t phys_from_bar(struct pci_dev_t *d)
{
    uint64_t best = 0, size = 0;

    for (unsigned i = 0; d && i < PCI_BAR_COUNT; i++) {
        if (d->bar_phys[i] && d->bar_space[i] != PCI_SPACE_IO &&
            d->bar_size[i] > size) {
            best = d->bar_phys[i];
            size = d->bar_size[i];
        }
    }
    return best;
}

/*
 * obp 3.31 on the u5 hands translate's result back without the pci space
 * bits (e1000000 for bar 1ffe1000000): it must fall inside a memory bar.
 */
static uint64_t check_bar(uint64_t pa, struct pci_dev_t *d)
{
    if (!pa || !d)
        return pa;
    for (unsigned i = 0; i < PCI_BAR_COUNT; i++) {
        uint64_t base = d->bar_phys[i], size = d->bar_size[i];

        if (!base || d->bar_space[i] == PCI_SPACE_IO)
            continue;
        if (pa >= base && pa - base < size)
            return pa;
        uint64_t fixed = (base & ~0xffffffffUL) | (pa & 0xffffffffUL);

        if (fixed >= base && fixed - base < size) {
            kprintf("obp-fb: %lx isn't in a bar, using %lx (bar %u)\n", pa, fixed, i);
            return fixed;
        }
    }
    kprintf("obp-fb: %lx isn't in a bar, ignoring it\n", pa);
    return 0;
}

static int set_format(uint32_t depth)
{
    fb.red_shift = fb.green_shift = fb.blue_shift = 0;
    fb.red_bits = fb.green_bits = fb.blue_bits = 0;
    switch (depth) {
    case 8:
        fb.bpp = 8;
        return E_OK;
    case 15:
    case 16:
        fb.bpp = 16;
        fb.red_shift = 11, fb.green_shift = 5, fb.blue_shift = 0;
        fb.red_bits = 5, fb.green_bits = 6, fb.blue_bits = 5;
        if (depth == 15)
            fb.red_shift = 10, fb.green_bits = 5;
        return E_OK;
    case 24:
    case 32:
        /* 24 only as 0x00rrggbb in a 32-bit word */
        if (fb.stride < fb.width * 4)
            return E_INVAL;
        fb.bpp = 32;
        fb.red_shift = 16, fb.green_shift = 8, fb.blue_shift = 0;
        fb.red_bits = fb.green_bits = fb.blue_bits = 8;
        return E_OK;
    }
    return E_INVAL;
}

static int obp_fb_init(void)
{
    char path[96], arg[8], card[128];
    const char *how, *from = "address";
    int forced = fb_bootarg(arg, sizeof arg) && strcmp(arg, "obp") == 0;
    uint32_t node = find_screen(&how);

    if (!node) {
        dev_path(prom_stdout_package(), path, sizeof path);
        kprintf("obp-fb: no display node, obp output is %s\n", path);
        return E_NODEV;
    }
    dev_path(node, path, sizeof path);
    fb_card(node, card, sizeof card);
    kprintf("obp-fb: %s (%s)\nobp-fb: %s\n", path, how, card);

    struct pci_dev_t *d = pci_find_node(node);

    for (unsigned i = 0; d && !forced && i < ARRAY_SIZE(native); i++) {
        if (d->vendor == native[i].vendor && d->device == native[i].device) {
            kprintf("obp-fb: left to %s\n", native[i].driver);
            return E_OK;
        }
    }

    fb.width = dev_prop_u32(node, "width", 0);
    fb.height = dev_prop_u32(node, "height", 0);
    uint32_t depth = dev_prop_u32(node, "depth", 8);

    fb.stride = dev_prop_u32(node, "linebytes", fb.width * ((depth + 7) / 8));
    if (!fb.width || !fb.height) {
        kprintf("obp-fb: %s: no width/height, obp didn't set a mode\n", path);
        return E_NODEV;
    }
    if (set_format(depth) != E_OK) {
        kprintf("obp-fb: %s: depth %u, linebytes %u not supported\n", path,
                depth, fb.stride);
        return E_INVAL;
    }

    fb.phys = check_bar(phys_from_address(node), d);
    if (!fb.phys) {
        from = "bar";
        fb.phys = phys_from_bar(d);
    }
    if (!fb.phys) {
        uint64_t size;

        from = "reg";
        if (dev_reg(node, 0, &fb.phys, &size) != E_OK)
            fb.phys = 0;
    }
    uint64_t bar = phys_from_bar(d);

    if (bar && fb.phys && bar != fb.phys)
        kprintf("obp-fb: largest bar at %lx, using %lx\n", bar, fb.phys);
    if (!fb.phys) {
        kprintf("obp-fb: %s: can't find the framebuffer's address\n", path);
        return E_NODEV;
    }
    if (d)
        pci_enable(d, 0);

    fb.mem_size = (uint64_t)fb.stride * fb.height;
    fb.pixels = mmu_map_io(fb.phys, fb.mem_size, MMU_IO_MEMORY);
    if (!fb.pixels)
        return E_NOMEM;

    if (fb.bpp == 8) {
        ihandle = prom_stdout_package() == node ? prom_stdout_ihandle() : 0;
        if (!ihandle)
            ihandle = prom_open(path);
        if (ihandle && ihandle != UINT32_MAX)
            fb.ops = &obp_fb_ops;
        else
            kprintf("obp-fb: can't open %s, keeping obp's palette\n", path);
    }

    fb.driver = "obp";
    fb.node = node;
    kprintf("obp-fb: %ux%ux%u, linebytes %u, from %s%s\n", fb.width, fb.height,
            depth, fb.stride, from, forced ? ", fb=obp" : "");
    fb_register(&fb);
    if (fb.ops && !fb.mono)
        check_palette();
    return E_OK;
}

DRIVER(fb_obp, obp_fb_init);
