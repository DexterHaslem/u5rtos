#include "fb.h"

#include "dev.h"
#include "errno.h"
#include "fbcon.h"
#include "kprintf.h"
#include "lib.h"
#include "mmu.h"
#include "obp.h"
#include "pmm.h"

static void fb_readback(struct fb_t *fb);
static void copy_fwd(uint8_t *dst, const uint8_t *src, size_t n);

void fb_blkcopy(void *dst, const void *src, size_t len);

#define BLK 64
#define BLK_CHUNK 4096          /* interrupts are off for one chunk */

static int no_blk;

static struct fb_t *fbs;
static unsigned fb_count;
static const char *const fb_names[] = { "fb0", "fb1", "fb2", "fb3" };

void fb_register(struct fb_t *fb)
{
    struct fb_t **link = &fbs;

    fb->name = fb_count < ARRAY_SIZE(fb_names) ? fb_names[fb_count] : "fb?";
    fb_count++;
    while (*link)
        link = &(*link)->next;
    fb->next = nullptr;
    *link = fb;
    char arg[8];

    if (fb->bpp == 8 && kbootarg("fbcon", arg, sizeof arg) && strcmp(arg, "mono") == 0)
        fb->mono = 1;
    /* the u5's m64 drops some 64-byte bursts, even with a membar after each */
    no_blk = !(kbootarg("fbblk", arg, sizeof arg) && strcmp(arg, "on") == 0);
    fb_init_palette(fb);
    kprintf("%s: %s %ux%u, %u bpp, stride %u, %lu KiB at %lx, mapped %p\n", fb->name,
            fb->driver, fb->width, fb->height, fb->bpp, fb->stride,
            fb->mem_size >> 10, fb->phys, fb->pixels);
    fb_readback(fb);
}

/* the last byte of the last line: does a write through our mapping stick? */
static void fb_readback(struct fb_t *fb)
{
    volatile uint8_t *p = (volatile uint8_t *)fb->pixels +
                          (size_t)fb->stride * fb->height - 1;
    uint8_t old = *p, a, b;

    *p = 0x5a;
    a = *p;
    *p = 0xa5;
    b = *p;
    *p = old;
    if (a != 0x5a || b != 0xa5)
        kprintf("%s: readback bad: wrote 5a/a5, got %02x/%02x\n", fb->name, a, b);
    else
        kprintf("%s: readback ok\n", fb->name);
}

int fb_bootarg(char *buf, size_t len)
{
    char args[128] = { 0 };
    uint32_t chosen = prom_finddevice("/chosen");

    prom_getprop(chosen, "bootargs", args, sizeof args - 1);
    for (const char *p = args; *p; p++) {
        size_t n = 0;

        if (strncmp(p, "fb=", 3) != 0 || (p != args && p[-1] != ' '))
            continue;
        for (p += 3; *p && *p != ' ' && n + 1 < len; p++)
            buf[n++] = *p;
        buf[n] = '\0';
        return 1;
    }
    return 0;
}

struct fb_t *fb_primary(void)
{
    return fbs;
}

struct fb_t *fb_next(struct fb_t *from)
{
    return from ? from->next : fbs;
}

int fb_set_mode(struct fb_t *fb, uint32_t width, uint32_t height, uint32_t bpp)
{
    int err;

    if (!fb->ops || !fb->ops->set_mode)
        return E_INVAL;
    fbcon_pause(fb);
    err = fb->ops->set_mode(fb, width, height, bpp);
    if (err == E_OK)
        fb_init_palette(fb);
    fbcon_resume(fb);
    return err;
}

/*
 * 8 bpp: 16-231 a 6x6x6 cube, 232-247 the 16 console colors. 0 and 255 stay
 * obp's (its text background and ink), so obp can still write over us.
 */
#define BASE16_FIRST FB_BASE16_FIRST

static const uint8_t base16[16][3] = {
    { 0x00, 0x00, 0x00 }, { 0xaa, 0x00, 0x00 }, { 0x00, 0xaa, 0x00 }, { 0xaa, 0x55, 0x00 },
    { 0x00, 0x00, 0xaa }, { 0xaa, 0x00, 0xaa }, { 0x00, 0xaa, 0xaa }, { 0xaa, 0xaa, 0xaa },
    { 0x55, 0x55, 0x55 }, { 0xff, 0x55, 0x55 }, { 0x55, 0xff, 0x55 }, { 0xff, 0xff, 0x55 },
    { 0x55, 0x55, 0xff }, { 0xff, 0x55, 0xff }, { 0x55, 0xff, 0xff }, { 0xff, 0xff, 0xff },
};

static unsigned cube_level(uint8_t v)
{
    return (v * 5u + 127u) / 255u;
}

uint32_t fb_color(const struct fb_t *fb, uint8_t r, uint8_t g, uint8_t b)
{
    if (fb->bpp == 8 && fb->mono)
        return r | g | b ? 255 : 0;
    if (fb->bpp == 8) {
        for (unsigned i = 0; i < 16; i++)
            if (base16[i][0] == r && base16[i][1] == g && base16[i][2] == b)
                return BASE16_FIRST + i;
        return 16 + 36 * cube_level(r) + 6 * cube_level(g) + cube_level(b);
    }
    return (uint32_t)(r >> (8 - fb->red_bits)) << fb->red_shift |
           (uint32_t)(g >> (8 - fb->green_bits)) << fb->green_shift |
           (uint32_t)(b >> (8 - fb->blue_bits)) << fb->blue_shift;
}

void fb_init_palette(struct fb_t *fb)
{
    uint8_t rgb[3];

    if (fb->bpp != 8 || fb->mono || !fb->ops || !fb->ops->set_palette)
        return;
    fb->ops->set_palette(fb, BASE16_FIRST, 16, &base16[0][0]);
    for (unsigned i = 0; i < 216; i++) {
        rgb[0] = (uint8_t)(i / 36 * 51);
        rgb[1] = (uint8_t)(i / 6 % 6 * 51);
        rgb[2] = (uint8_t)(i % 6 * 51);
        fb->ops->set_palette(fb, 16 + i, 1, rgb);
    }
}

static int ends_with(const char *s, const char *tail)
{
    size_t n = strlen(s), t = strlen(tail);

    return n >= t && strcmp(s + n - t, tail) == 0;
}

/*
 * "SUNW,m64B, pci 1002:4750 dev 2, onboard". the u5's own mach64 sits at
 * pci@1,1 device 2; anything else is a card in a slot.
 */
void fb_card(uint32_t node, char *buf, size_t len)
{
    char name[DEV_NAME_MAX], compat[DEV_NAME_MAX] = { 0 }, parent[96];
    uint32_t vendor = dev_prop_u32(node, "vendor-id", UINT32_MAX);
    uint32_t device = dev_prop_u32(node, "device-id", UINT32_MAX);
    uint32_t reg[5] = { 0 };
    unsigned slot;
    size_t at;

    prom_getprop(node, "reg", reg, sizeof reg);
    slot = reg[0] >> 11 & 0x1f;

    dev_name(node, name, sizeof name);
    at = (size_t)fmt_snprintf(buf, len, "%s", name);
    prom_getprop(node, "compatible", compat, sizeof compat - 1);
    if (compat[0] && strcmp(compat, name) != 0 && at < len)
        at += (size_t)fmt_snprintf(buf + at, len - at, " (%s)", compat);
    if (vendor == UINT32_MAX) {
        if (at < len)
            fmt_snprintf(buf + at, len - at, ", not pci");
        return;
    }
    dev_path(prom_parent(node), parent, sizeof parent);
    if (at < len)
        fmt_snprintf(buf + at, len - at, ", pci %04x:%04x dev %u, %s", vendor,
                     device, slot,
                     ends_with(parent, "/pci@1,1") && slot == 2 ? "onboard" : "add-in card");
}

void fb_print(void)
{
    if (!fbs)
        kprintf("no framebuffer\n");
    for (struct fb_t *fb = fbs; fb; fb = fb->next) {
        kprintf("%s: %s %ux%u, %u bpp, stride %u, at %lx (mapped %p), %lu KiB\n",
                fb->name, fb->driver, fb->width, fb->height, fb->bpp,
                fb->stride, fb->phys, fb->pixels, fb->mem_size >> 10);
        char card[128];

        fb_card(fb->node, card, sizeof card);
        kprintf("     %s%s\n", card,
                fb->node == prom_stdout_package() ? ", obp console" : "");
        if (fb->bpp > 8)
            kprintf("     red %u@%u green %u@%u blue %u@%u, big-endian\n",
                    fb->red_bits, fb->red_shift, fb->green_bits,
                    fb->green_shift, fb->blue_bits, fb->blue_shift);
        if (fb->ops && fb->ops->set_mode)
            kprintf("     modes up to %ux%u\n", fb->max_width, fb->max_height);
    }
}

static void copy_fwd(uint8_t *dst, const uint8_t *src, size_t n)
{
    while (n && ((uintptr_t)dst & 7)) {
        *dst++ = *src++;
        n--;
    }
    if (!((uintptr_t)src & 7)) {
        uint64_t *d = (uint64_t *)dst;
        const uint64_t *s = (const uint64_t *)src;

        for (; n >= 8; n -= 8)
            *d++ = *s++;
        dst = (uint8_t *)d;
        src = (const uint8_t *)s;
    }
    while (n--)
        *dst++ = *src++;
}

/* ram to the card: 64-byte block stores where src and dst line up */
void fb_copy_to_card(void *dst, const void *src, size_t n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;

    if (no_blk || n < 2 * BLK || (((uintptr_t)d ^ (uintptr_t)s) & (BLK - 1))) {
        copy_fwd(d, s, n);
        return;
    }
    size_t head = (BLK - ((uintptr_t)d & (BLK - 1))) & (BLK - 1);

    copy_fwd(d, s, head);
    d += head, s += head, n -= head;
    while (n >= BLK) {
        size_t c = n & ~(size_t)(BLK - 1);

        if (c > BLK_CHUNK)
            c = BLK_CHUNK;
        fb_blkcopy(d, s, c);
        d += c, s += c, n -= c;
    }
    copy_fwd(d, s, n);
}

/* glyph bits to pixel masks, leftmost pixel in the high bytes */
static uint64_t expand8[256], expand16[16], expand32[4];

static void build_expand(void)
{
    for (unsigned i = 0; i < 256; i++) {
        uint64_t v = 0;

        for (int b = 7; b >= 0; b--)
            v = v << 8 | (i >> b & 1 ? 0xff : 0);
        expand8[i] = v;
    }
    for (unsigned i = 0; i < 16; i++) {
        uint64_t v = 0;

        for (int b = 3; b >= 0; b--)
            v = v << 16 | (i >> b & 1 ? 0xffff : 0);
        expand16[i] = v;
    }
    for (unsigned i = 0; i < 4; i++)
        expand32[i] = (i & 2 ? 0xffffffff00000000UL : 0) | (i & 1 ? 0xffffffffUL : 0);
}

static uint64_t replicate(uint32_t c, uint32_t bpp)
{
    if (bpp == 8)
        return (c & 0xff) * 0x0101010101010101UL;
    if (bpp == 16)
        return (c & 0xffff) * 0x0001000100010001UL;
    return (uint64_t)c * 0x0000000100000001UL;
}

int fb_surface_init(struct fb_surface_t *s, struct fb_t *fb)
{
    build_expand();
    s->fb = fb;
    s->width = fb->width;
    s->height = fb->height;
    s->stride = fb->stride;
    s->bpp = fb->bpp;
    s->bytes = (size_t)fb->stride * fb->height;

    uint64_t phys = pmm_alloc_pages(pages_for(s->bytes));

    if (!phys) {
        s->pixels = nullptr;
        return E_NOMEM;
    }
    s->pixels = phys_to_virt(phys);
    memset(s->pixels, 0, s->bytes);
    fb_surface_dirty(s, 0, 0, s->width, s->height);
    return E_OK;
}

void fb_surface_free(struct fb_surface_t *s)
{
    if (s->pixels)
        pmm_free_pages(virt_to_phys(s->pixels), pages_for(s->bytes));
    s->pixels = nullptr;
}

void fb_surface_dirty(struct fb_surface_t *s, uint32_t x, uint32_t y,
                       uint32_t w, uint32_t h)
{
    uint32_t x1 = x + w > s->width ? s->width : x + w;
    uint32_t y1 = y + h > s->height ? s->height : y + h;

    if (x >= x1 || y >= y1)
        return;
    if (s->dirty_x1 == 0) {
        s->dirty_x0 = x;
        s->dirty_y0 = y;
        s->dirty_x1 = x1;
        s->dirty_y1 = y1;
        return;
    }
    if (x < s->dirty_x0)
        s->dirty_x0 = x;
    if (y < s->dirty_y0)
        s->dirty_y0 = y;
    if (x1 > s->dirty_x1)
        s->dirty_x1 = x1;
    if (y1 > s->dirty_y1)
        s->dirty_y1 = y1;
}

static inline void put_pixel(uint8_t *p, uint32_t bpp, uint32_t c)
{
    if (bpp == 32)
        *(uint32_t *)p = c;
    else if (bpp == 16)
        *(uint16_t *)p = (uint16_t)c;
    else
        *p = (uint8_t)c;
}

void fb_surface_fill(struct fb_surface_t *s, uint32_t x, uint32_t y,
                     uint32_t w, uint32_t h, uint32_t color)
{
    uint32_t bytes = s->bpp / 8;

    if (x >= s->width || y >= s->height)
        return;
    if (w > s->width - x)
        w = s->width - x;
    if (h > s->height - y)
        h = s->height - y;
    for (uint32_t row = y; row < y + h; row++) {
        uint8_t *p = s->pixels + (size_t)row * s->stride + (size_t)x * bytes;

        if (s->bpp == 8) {
            memset(p, (int)(color & 0xff), w);
            continue;
        }
        for (uint32_t i = 0; i < w; i++, p += bytes)
            put_pixel(p, s->bpp, color);
    }
    fb_surface_dirty(s, x, y, w, h);
}

void fb_surface_glyph8(struct fb_surface_t *s, uint32_t x, uint32_t y,
                       const uint8_t *rows, uint32_t h, uint32_t fg, uint32_t bg)
{
    if (x + 8 > s->width || y + h > s->height)
        return;
    uint8_t *at = s->pixels + (size_t)y * s->stride + (size_t)x * (s->bpp / 8);

    if (!((uintptr_t)at & 7) && !(s->stride & 7)) {
        uint64_t f = replicate(fg, s->bpp), b = replicate(bg, s->bpp);

        for (uint32_t r = 0; r < h; r++, at += s->stride) {
            uint64_t *p = (uint64_t *)at;
            unsigned bits = rows ? rows[r] : 0;

            if (s->bpp == 8) {
                uint64_t m = expand8[bits];

                p[0] = (f & m) | (b & ~m);
            } else if (s->bpp == 16) {
                uint64_t m0 = expand16[bits >> 4], m1 = expand16[bits & 15];

                p[0] = (f & m0) | (b & ~m0);
                p[1] = (f & m1) | (b & ~m1);
            } else {
                for (int i = 0; i < 4; i++) {
                    uint64_t m = expand32[bits >> (6 - 2 * i) & 3];

                    p[i] = (f & m) | (b & ~m);
                }
            }
        }
        fb_surface_dirty(s, x, y, 8, h);
        return;
    }
    for (uint32_t r = 0; r < h; r++) {
        uint8_t *line = s->pixels + (size_t)(y + r) * s->stride;
        unsigned bits = rows ? rows[r] : 0;

        if (s->bpp == 32) {
            uint32_t *p = (uint32_t *)line + x;

            for (int i = 0; i < 8; i++)
                p[i] = bits & (0x80 >> i) ? fg : bg;
        } else if (s->bpp == 16) {
            uint16_t *p = (uint16_t *)line + x;

            for (int i = 0; i < 8; i++)
                p[i] = (uint16_t)(bits & (0x80 >> i) ? fg : bg);
        } else {
            uint8_t *p = line + x;

            for (int i = 0; i < 8; i++)
                p[i] = (uint8_t)(bits & (0x80 >> i) ? fg : bg);
        }
    }
    fb_surface_dirty(s, x, y, 8, h);
}

void fb_surface_move_lines(struct fb_surface_t *s, uint32_t dst_y, uint32_t src_y,
                           uint32_t h)
{
    size_t n = (size_t)h * s->stride;

    if (dst_y == src_y || h == 0)
        return;
    if (dst_y < src_y) {
        copy_fwd(s->pixels + (size_t)dst_y * s->stride,
                 s->pixels + (size_t)src_y * s->stride, n);
    } else {
        for (uint32_t i = h; i-- > 0;)
            copy_fwd(s->pixels + (size_t)(dst_y + i) * s->stride,
                     s->pixels + (size_t)(src_y + i) * s->stride, s->stride);
    }
    fb_surface_dirty(s, 0, dst_y, s->width, h);
}

void fb_surface_flush(struct fb_surface_t *s)
{
    struct fb_t *fb = s->fb;
    uint32_t bytes = s->bpp / 8;

    if (s->dirty_x1 == 0)
        return;
    size_t off = (size_t)s->dirty_x0 * bytes;
    size_t len = (size_t)(s->dirty_x1 - s->dirty_x0) * bytes;

    if (s->dirty_x0 == 0 && s->dirty_x1 == s->width) {
        size_t start = (size_t)s->dirty_y0 * s->stride;

        fb_copy_to_card((uint8_t *)fb->pixels + start, s->pixels + start,
                        (size_t)(s->dirty_y1 - s->dirty_y0) * s->stride);
    } else {
        for (uint32_t y = s->dirty_y0; y < s->dirty_y1; y++) {
            size_t at = (size_t)y * s->stride + off;

            fb_copy_to_card((uint8_t *)fb->pixels + at, s->pixels + at, len);
        }
    }
    s->dirty_x1 = 0;
}

void fb_surface_flush_lines(struct fb_surface_t *s, uint32_t y0, uint32_t y1)
{
    size_t start = (size_t)y0 * s->stride;

    if (y1 > s->height)
        y1 = s->height;
    if (y0 < y1)
        fb_copy_to_card((uint8_t *)s->fb->pixels + start, s->pixels + start,
                        (size_t)(y1 - y0) * s->stride);
}
