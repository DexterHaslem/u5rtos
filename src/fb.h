#ifndef FB_H
#define FB_H

#include <stddef.h>
#include <stdint.h>

struct fb_t;

struct fb_ops_t {
    int (*set_mode)(struct fb_t *fb, uint32_t width, uint32_t height, uint32_t bpp);
    void (*set_palette)(struct fb_t *fb, unsigned first, unsigned count,
                        const uint8_t *rgb);
};

struct fb_t {
    const char *name;           /* "fb0" */
    const char *driver;         /* "qemu-vga", "obp" */
    uint32_t node;

    uint32_t width, height;
    uint32_t stride;            /* bytes from one line to the next */
    uint32_t bpp;               /* 8, 16 or 32 */
    uint8_t red_shift, red_bits;
    uint8_t green_shift, green_bits;
    uint8_t blue_shift, blue_bits;

    void *pixels;               /* the first visible pixel, mapped */
    uint64_t phys;              /* card memory */
    uint64_t mem_size;
    uint32_t max_width, max_height; /* what set_mode accepts, 0 if fixed */
    int mono;                   /* 8 bpp: only obp's paper (0) and ink (255) */

    const struct fb_ops_t *ops;
    void *priv;
    struct fb_t *next;
};

void fb_register(struct fb_t *fb);

struct fb_t *fb_primary(void);
struct fb_t *fb_next(struct fb_t *from);

int fb_set_mode(struct fb_t *fb, uint32_t width, uint32_t height, uint32_t bpp);

uint32_t fb_color(const struct fb_t *fb, uint8_t r, uint8_t g, uint8_t b);

void fb_init_palette(struct fb_t *fb);

void fb_print(void);

void fb_card(uint32_t node, char *buf, size_t len);

#define FB_BASE16_FIRST 232     /* 8 bpp: index of console color 0 */

int fb_bootarg(char *buf, size_t len);

struct fb_surface_t {
    struct fb_t *fb;
    uint8_t *pixels;
    uint32_t width, height, stride, bpp;
    size_t bytes;
    uint32_t dirty_x0, dirty_y0, dirty_x1, dirty_y1; /* x1 == 0: clean */
};

int fb_surface_init(struct fb_surface_t *s, struct fb_t *fb);
void fb_surface_free(struct fb_surface_t *s);

void fb_surface_dirty(struct fb_surface_t *s, uint32_t x, uint32_t y,
                       uint32_t w, uint32_t h);
void fb_surface_fill(struct fb_surface_t *s, uint32_t x, uint32_t y,
                     uint32_t w, uint32_t h, uint32_t color);
void fb_surface_glyph8(struct fb_surface_t *s, uint32_t x, uint32_t y,
                       const uint8_t *rows, uint32_t h, uint32_t fg, uint32_t bg);
void fb_surface_move_lines(struct fb_surface_t *s, uint32_t dst_y, uint32_t src_y,
                           uint32_t h);
void fb_surface_flush(struct fb_surface_t *s);
void fb_surface_flush_lines(struct fb_surface_t *s, uint32_t y0, uint32_t y1);

void fb_copy_to_card(void *dst, const void *src, size_t n);

#endif
