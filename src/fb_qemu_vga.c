#include "driver.h"
#include "cpu.h"
#include "dev.h"
#include "errno.h"
#include "fb.h"
#include "kprintf.h"
#include "lib.h"
#include "mmu.h"
#include "obp.h"
#include "pci.h"

#define QEMU_VGA_VENDOR 0x1234
#define QEMU_VGA_DEVICE 0x1111

/* bar2 layout. */
#define VGA_PORTS  0x400       /* port p is at vga_ports + p - 0x3c0 */
#define DISPI_REGS 0x500
#define QEXT_SIZE  0x600
#define QEXT_ENDIAN 0x604
#define QEXT_BIG    0xbebebebeu
#define QEXT_LITTLE 0x1e1e1e1eu

/* dispi indexes. */
#define DISPI_ID          0x0
#define DISPI_XRES        0x1
#define DISPI_YRES        0x2
#define DISPI_BPP         0x3
#define DISPI_ENABLE      0x4
#define DISPI_BANK        0x5
#define DISPI_VIRT_WIDTH  0x6
#define DISPI_VIRT_HEIGHT 0x7
#define DISPI_X_OFFSET    0x8
#define DISPI_Y_OFFSET    0x9
#define DISPI_VIDEO_MEM_64K 0xa

#define DISPI_ID0         0xb0c0 /* ..0xb0c5 */
#define DISPI_ENABLED     0x01
#define DISPI_LFB_ENABLED 0x40

#define VGA_ATT_W  0x3c0
#define VGA_DAC_W_INDEX 0x3c8
#define VGA_DAC_DATA    0x3c9
#define VGA_IS1_R  0x3da        /* reading it resets the 0x3c0 flip-flop */

#define DEFAULT_W 1024
#define DEFAULT_H 768
#define DEFAULT_BPP 32
#define MAX_W 4096
#define MAX_H 4096

static struct fb_t fb;
static uint64_t regs;           /* bar2 physical */
static void *vram;              /* bar0, mapped */
static int big_endian;

static uint16_t dispi_read(unsigned index)
{
    return phys_read16_le(regs + DISPI_REGS + index * 2);
}

static void dispi_write(unsigned index, uint16_t v)
{
    phys_write16_le(regs + DISPI_REGS + index * 2, v);
}

static uint8_t vga_read(unsigned port)
{
    return phys_read8(regs + VGA_PORTS + port - 0x3c0);
}

static void vga_write(unsigned port, uint8_t v)
{
    phys_write8(regs + VGA_PORTS + port - 0x3c0, v);
}

static int read_mode(void)
{
    uint32_t bpp = dispi_read(DISPI_BPP);
    uint32_t vwidth = dispi_read(DISPI_VIRT_WIDTH);

    fb.width = dispi_read(DISPI_XRES);
    fb.height = dispi_read(DISPI_YRES);
    if (bpp != 8 && bpp != 16 && bpp != 32)
        return E_INVAL;
    fb.bpp = bpp;
    fb.stride = (vwidth > fb.width ? vwidth : fb.width) * (bpp / 8);
    uint32_t yoff = dispi_read(DISPI_Y_OFFSET), xoff = dispi_read(DISPI_X_OFFSET);

    fb.pixels = (uint8_t *)vram + (size_t)yoff * fb.stride + (size_t)xoff * (bpp / 8);

    if (bpp == 32 && big_endian) {
        fb.red_shift = 16, fb.green_shift = 8, fb.blue_shift = 0;
        fb.red_bits = fb.green_bits = fb.blue_bits = 8;
    } else if (bpp == 32) {
        /* little-endian 0x00rrggbb, read as a big-endian word. */
        fb.red_shift = 8, fb.green_shift = 16, fb.blue_shift = 24;
        fb.red_bits = fb.green_bits = fb.blue_bits = 8;
    } else if (bpp == 16) {
        if (!big_endian)
            return E_INVAL;         /* the bytes of a 565 pixel swapped: no shifts say that */
        fb.red_shift = 11, fb.green_shift = 5, fb.blue_shift = 0;
        fb.red_bits = 5, fb.green_bits = 6, fb.blue_bits = 5;
    } else {
        fb.red_shift = fb.green_shift = fb.blue_shift = 0;
        fb.red_bits = fb.green_bits = fb.blue_bits = 0;
    }
    return E_OK;
}

static int qemu_vga_set_mode(struct fb_t *f, uint32_t w, uint32_t h, uint32_t bpp)
{
    if ((bpp != 8 && bpp != 16 && bpp != 32) || (bpp == 16 && !big_endian) ||
        w < 320 || h < 200 || w > MAX_W || h > MAX_H || (w & 7) ||
        (uint64_t)w * h * (bpp / 8) > fb.mem_size)
        return E_INVAL;

    /* unblank: palette address source on (the attribute index's bit 5). */
    (void)vga_read(VGA_IS1_R);
    vga_write(VGA_ATT_W, 0x20);

    dispi_write(DISPI_ENABLE, 0);
    dispi_write(DISPI_BPP, (uint16_t)bpp);
    dispi_write(DISPI_XRES, (uint16_t)w);
    dispi_write(DISPI_YRES, (uint16_t)h);
    dispi_write(DISPI_BANK, 0);
    dispi_write(DISPI_VIRT_WIDTH, (uint16_t)w);
    dispi_write(DISPI_VIRT_HEIGHT, (uint16_t)h);
    dispi_write(DISPI_X_OFFSET, 0);
    dispi_write(DISPI_Y_OFFSET, 0);
    dispi_write(DISPI_ENABLE, DISPI_ENABLED | DISPI_LFB_ENABLED);

    int err = read_mode();

    if (err == E_OK && (fb.width != w || fb.height != h || fb.bpp != bpp))
        err = E_INVAL;
    kdebug("qemu-vga: set %ux%ux%u -> %ux%ux%u stride %u (%d)\n", w, h, bpp,
           fb.width, fb.height, fb.bpp, fb.stride, err);
    return err;
}

/* 8 bpp: the vga dac, 6 bits per component. */
static void qemu_vga_set_palette(struct fb_t *f, unsigned first, unsigned count,
                             const uint8_t *rgb)
{
    vga_write(VGA_DAC_W_INDEX, (uint8_t)first);
    for (unsigned i = 0; i < count * 3; i++)
        vga_write(VGA_DAC_DATA, rgb[i] >> 2);
}

static const struct fb_ops_t qemu_vga_ops = {
    .set_mode = qemu_vga_set_mode,
    .set_palette = qemu_vga_set_palette,
};

static unsigned parse_num(const char **p)
{
    unsigned v = 0;

    while (**p >= '0' && **p <= '9')
        v = v * 10 + (unsigned)(*(*p)++ - '0');
    return v;
}

static int bootarg_mode(uint32_t *w, uint32_t *h, uint32_t *bpp)
{
    char arg[32];
    const char *p = arg;

    if (!fb_bootarg(arg, sizeof arg))
        return 0;
    *w = parse_num(&p);
    if (*p++ != 'x')
        return 0;
    *h = parse_num(&p);
    *bpp = DEFAULT_BPP;
    if (*p == 'x') {
        p++;
        *bpp = parse_num(&p);
    }
    return *w && *h;
}

static int qemu_vga_init(void)
{
    struct pci_dev_t *d = pci_find(QEMU_VGA_VENDOR, QEMU_VGA_DEVICE, nullptr);
    char path[96], arg[8];

    if (!d)
        return E_NODEV;
    if (fb_bootarg(arg, sizeof arg) && strcmp(arg, "obp") == 0)
        return E_OK;            /* fb=obp: leave it to the obp driver */
    dev_path(d->node, path, sizeof path);
    if (!d->bar_phys[0] || !d->bar_phys[2]) {
        kprintf("qemu-vga: %s has no %s BAR\n", path,
                d->bar_phys[0] ? "MMIO (BAR2)" : "framebuffer (BAR0)");
        return E_NODEV;
    }
    regs = d->bar_phys[2];
    pci_enable(d, 0);

    uint16_t id = dispi_read(DISPI_ID);

    if ((id & 0xfff0) != DISPI_ID0) {
        kprintf("qemu-vga: %s: no DISPI registers (id %x)\n", path, id);
        return E_NODEV;
    }
    fb.mem_size = d->bar_size[0];
    if (id >= DISPI_ID0 + 2) {
        uint64_t mem = (uint64_t)dispi_read(DISPI_VIDEO_MEM_64K) << 16;

        if (mem && mem < fb.mem_size)
            fb.mem_size = mem;
    }
    vram = mmu_map_io(d->bar_phys[0], fb.mem_size, MMU_IO_MEMORY);
    if (!vram)
        return E_NOMEM;

    if (phys_read32_le(regs + QEXT_SIZE) >= 8) {
        phys_write32_le(regs + QEXT_ENDIAN, QEXT_BIG);
        big_endian = phys_read32_le(regs + QEXT_ENDIAN) == QEXT_BIG;
    }

    fb.driver = "qemu-vga";
    fb.node = d->node;
    fb.phys = d->bar_phys[0];
    fb.max_width = MAX_W;
    fb.max_height = MAX_H;
    fb.ops = &qemu_vga_ops;

    uint16_t enable = dispi_read(DISPI_ENABLE);
    int err;

    kdebug("qemu-vga: OBP width %u height %u depth %u linebytes %u\n",
           dev_prop_u32(d->node, "width", 0), dev_prop_u32(d->node, "height", 0),
           dev_prop_u32(d->node, "depth", 0), dev_prop_u32(d->node, "linebytes", 0));
    if ((enable & DISPI_ENABLED) && read_mode() == E_OK) {
        kprintf("qemu-vga: %s, DISPI %x, keeping OBP's %ux%ux%u%s\n", path, id,
                fb.width, fb.height, fb.bpp, big_endian ? "" : ", little-endian");
    } else {
        uint32_t w = DEFAULT_W, h = DEFAULT_H, bpp = DEFAULT_BPP;
        const char *from = "default";

        if (bootarg_mode(&w, &h, &bpp))
            from = "fb=";
        err = qemu_vga_set_mode(&fb, w, h, bpp);
        if (err != E_OK && from[0] == 'f') {
            kprintf("qemu-vga: can't set %ux%ux%u, using the default\n", w, h, bpp);
            from = "default";
            err = qemu_vga_set_mode(&fb, w = DEFAULT_W, h = DEFAULT_H, bpp = DEFAULT_BPP);
        }
        if (err != E_OK) {
            kprintf("qemu-vga: mode set failed (%d)\n", err);
            return err;
        }
        kprintf("qemu-vga: %s, DISPI %x, set %ux%ux%u (%s)%s\n", path, id, w, h,
                bpp, from, big_endian ? "" : ", little-endian");
    }
    fb_register(&fb);
    return E_OK;
}

DRIVER(fb_qemu_vga, qemu_vga_init);
