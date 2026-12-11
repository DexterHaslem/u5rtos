#include "fbcon.h"

#include "cpu.h"
#include "errno.h"
#include "fb.h"
#include "font.h"
#include "kprintf.h"
#include "lib.h"
#include "mmu.h"
#include "obp.h"
#include "pmm.h"
#include "sync.h"
#include "task.h"

#define RING_SIZE 16384         /* power of two */
#define DEFAULT_ATTR 0x07       /* bg << 4 | fg, palette indexes */
#define CSI_MAX_PARAMS 4

static char ring[RING_SIZE];
static uint64_t ring_head, ring_tail;
static uint64_t ring_dropped;
static int active;
static int mute_after_frame;    /* obp keeps printing until our first frame is up */
static struct task_t *task;

static struct semaphore_t wake;
static struct mutex_t lock;     /* everything below: the task, pause/resume */

static struct fb_t *fb;
static int ready;
static struct fb_surface_t surface;
static uint16_t *grid;          /* attr << 8 | char, cols * rows */
static uint8_t *row_dirty;
static uint64_t grid_pages;
static unsigned cols, rows;
static unsigned cur_x, cur_y;
static int cursor_drawn_y = -1; /* row the cursor was last drawn in */
static unsigned pending_scroll; /* lines scrolled since the last flush */
static uint8_t attr = DEFAULT_ATTR;
static uint32_t colors[16];
static uint64_t flushes, scrolled_lines;

/* escape sequences: esc [ params letter. */
static enum { S_TEXT, S_ESC, S_CSI } esc_state;
static unsigned csi_params[CSI_MAX_PARAMS], csi_count;

static void mark_all(void)
{
    memset(row_dirty, 1, rows);
}

static void clear_rows(unsigned from, unsigned to)
{
    for (unsigned r = from; r < to; r++) {
        for (unsigned c = 0; c < cols; c++)
            grid[r * cols + c] = (uint16_t)(attr << 8 | ' ');
        row_dirty[r] = 1;
    }
}

static void scroll_up(void)
{
    memmove(grid, grid + cols, (size_t)(rows - 1) * cols * sizeof *grid);
    memmove(row_dirty, row_dirty + 1, rows - 1);
    clear_rows(rows - 1, rows);
    pending_scroll++;
    scrolled_lines++;
    if (cursor_drawn_y >= 0)
        cursor_drawn_y--;
}

static void line_feed(void)
{
    if (cur_y + 1 < rows)
        cur_y++;
    else
        scroll_up();
}

static void put_char(char ch)
{
    if (cur_x >= cols) {            /* wrap, deferred until something follows */
        cur_x = 0;
        line_feed();
    }
    grid[cur_y * cols + cur_x] = (uint16_t)(attr << 8 | (uint8_t)ch);
    row_dirty[cur_y] = 1;
    cur_x++;
}

/* sgr: 0 reset, 1 bright, 30-37 / 90-97 foreground, 40-47 background. */
static void sgr(void)
{
    if (csi_count == 0)
        csi_params[csi_count++] = 0;
    for (unsigned i = 0; i < csi_count; i++) {
        unsigned p = csi_params[i];

        if (p == 0)
            attr = DEFAULT_ATTR;
        else if (p == 1)
            attr |= 0x08;
        else if (p >= 30 && p <= 37)
            attr = (uint8_t)((attr & 0xf8) | (p - 30));
        else if (p >= 90 && p <= 97)
            attr = (uint8_t)((attr & 0xf0) | (p - 90 + 8));
        else if (p >= 40 && p <= 47)
            attr = (uint8_t)((attr & 0x0f) | (p - 40) << 4);
    }
}

static void csi_final(char ch)
{
    unsigned p0 = csi_count ? csi_params[0] : 0;

    switch (ch) {
    case 'm':
        sgr();
        break;
    case 'H':                       /* row;col, 1-based */
        cur_y = p0 ? p0 - 1 : 0;
        cur_x = csi_count > 1 && csi_params[1] ? csi_params[1] - 1 : 0;
        if (cur_y >= rows)
            cur_y = rows - 1;
        if (cur_x >= cols)
            cur_x = cols - 1;
        break;
    case 'J':                       /* 2: whole screen, else cursor to end */
        if (p0 == 2) {
            clear_rows(0, rows);
        } else {
            for (unsigned c = cur_x; c < cols; c++)
                grid[cur_y * cols + c] = (uint16_t)(attr << 8 | ' ');
            row_dirty[cur_y] = 1;
            clear_rows(cur_y + 1, rows);
        }
        break;
    case 'K':                       /* cursor to end of line */
        for (unsigned c = cur_x; c < cols; c++)
            grid[cur_y * cols + c] = (uint16_t)(attr << 8 | ' ');
        row_dirty[cur_y] = 1;
        break;
    default:
        break;
    }
}

static void process(char ch)
{
    if (esc_state == S_ESC) {
        esc_state = ch == '[' ? S_CSI : S_TEXT;
        csi_count = 0;
        csi_params[0] = 0;
        return;
    }
    if (esc_state == S_CSI) {
        if (ch >= '0' && ch <= '9') {
            if (csi_count == 0)
                csi_count = 1;
            if (csi_count <= CSI_MAX_PARAMS)
                csi_params[csi_count - 1] = csi_params[csi_count - 1] * 10 +
                                            (unsigned)(ch - '0');
        } else if (ch == ';') {
            if (csi_count == 0)
                csi_count = 1;
            if (csi_count < CSI_MAX_PARAMS)
                csi_params[csi_count++] = 0;
        } else if (ch >= 0x40 && ch <= 0x7e) {
            if (csi_count > CSI_MAX_PARAMS)
                csi_count = CSI_MAX_PARAMS;
            csi_final(ch);
            esc_state = S_TEXT;
        }
        return;
    }
    switch (ch) {
    case '\n':
        cur_x = 0;
        line_feed();
        break;
    case '\r':
        cur_x = 0;
        break;
    case '\b':
        if (cur_x >= cols)
            cur_x = cols - 1;
        if (cur_x)
            cur_x--;
        break;
    case '\t':
        do
            put_char(' ');
        while (cur_x % 8 && cur_x < cols);
        break;
    case 0x1b:
        esc_state = S_ESC;
        break;
    default:
        if ((unsigned char)ch >= 0x20 && (unsigned char)ch < 0x7f)
            put_char(ch);
        break;
    }
}

static void render_row(unsigned r)
{
    unsigned cx = cur_x < cols ? cur_x : cols - 1;

    for (unsigned c = 0; c < cols; c++) {
        uint16_t cell = grid[r * cols + c];
        unsigned ch = cell & 0xff;
        uint32_t fg = colors[cell >> 8 & 0x0f], bg = colors[cell >> 12 & 0x0f];
        const uint8_t *glyph = ch > FONT_FIRST && ch < FONT_FIRST + FONT_GLYPHS
                                   ? font8x16[ch - FONT_FIRST] : nullptr;

        if (r == cur_y && c == cx) {
            uint32_t t = fg;

            fg = bg;
            bg = t;
        }
        fb_surface_glyph8(&surface, c * FONT_W, r * FONT_H, glyph, FONT_H, fg, bg);
    }
    row_dirty[r] = 0;
}

static void flush(void)
{
    if (pending_scroll >= rows) {
        mark_all();
    } else if (pending_scroll) {
        fb_surface_move_lines(&surface, 0, pending_scroll * FONT_H,
                              (rows - pending_scroll) * FONT_H);
    }
    pending_scroll = 0;
    if (cursor_drawn_y >= 0 && (unsigned)cursor_drawn_y < rows)
        row_dirty[cursor_drawn_y] = 1;
    row_dirty[cur_y] = 1;

    /* only redraw run of affected rows */
    int whole = surface.dirty_x1 != 0;
    int start = -1;

    for (unsigned r = 0; r <= rows; r++) {
        if (r < rows && row_dirty[r]) {
            render_row(r);
            if (start < 0)
                start = (int)r;
        } else if (start >= 0) {
            if (!whole)
                fb_surface_flush_lines(&surface, (unsigned)start * FONT_H, r * FONT_H);
            start = -1;
        }
    }
    cursor_drawn_y = (int)cur_y;
    if (whole)
        fb_surface_flush(&surface);
    surface.dirty_x1 = 0;
    flushes++;
}

static void fbcon_task(void *arg)
{
    char chunk[256];

    for (;;) {
        semaphore_wait(&wake, WAIT_FOREVER);
        mutex_lock(&lock);
        for (;;) {
            size_t n = 0;
            uint64_t flags = irq_save();

            while (n < sizeof chunk && ring_tail < ring_head)
                chunk[n++] = ring[ring_tail++ % RING_SIZE];
            irq_restore(flags);
            if (n == 0)
                break;
            if (ready)
                for (size_t i = 0; i < n; i++)
                    process(chunk[i]);
        }
        if (ready)
            flush();
        mutex_unlock(&lock);
        if (ready && mute_after_frame) {
            mute_after_frame = 0;
            kprintf_mute_prom(1);
            kprintf("fbcon: first frame up, obp output off\n");
        }
    }
}

int fbcon_owns(const struct task_t *t)
{
    return t && t == task;
}

void fbcon_write(const char *buf, size_t len)
{
    if (!active)
        return;
    uint64_t flags = irq_save();

    for (size_t i = 0; i < len; i++) {
        if (ring_head - ring_tail >= RING_SIZE) {
            ring_dropped += len - i;
            break;
        }
        ring[ring_head++ % RING_SIZE] = buf[i];
    }
    irq_restore(flags);
    semaphore_signal(&wake);
}

static int build(void)
{
    unsigned old_cols = cols, old_rows = rows;
    uint16_t *old_grid = grid;
    uint64_t old_pages = grid_pages;

    cols = fb->width / FONT_W;
    rows = fb->height / FONT_H;
    if (cols == 0 || rows == 0)
        return E_INVAL;
    grid_pages = pages_for((size_t)cols * rows * sizeof *grid + rows);

    uint64_t phys = pmm_alloc_pages(grid_pages);

    if (!phys)
        return E_NOMEM;
    grid = phys_to_virt(phys);
    row_dirty = (uint8_t *)(grid + (size_t)cols * rows);
    clear_rows(0, rows);

    if (old_grid) {
        unsigned keep = old_rows < rows ? old_rows : rows;
        unsigned width = old_cols < cols ? old_cols : cols;
        unsigned first = old_rows - keep;     /* old row that becomes row 0 */

        if (cur_y + 1 < keep + first)         /* the cursor's row stays in view */
            first = cur_y + 1 > keep ? cur_y + 1 - keep : 0;
        for (unsigned r = 0; r < keep; r++)
            memcpy(grid + r * cols, old_grid + (first + r) * old_cols,
                   width * sizeof *grid);
        cur_y = cur_y >= first ? cur_y - first : 0;
        if (cur_y >= rows)
            cur_y = rows - 1;
        pmm_free_pages(virt_to_phys(old_grid), old_pages);
    }
    if (cur_x > cols)
        cur_x = cols;

    for (unsigned i = 0; i < 16; i++) {
        static const uint8_t rgb[16][3] = {
            { 0x00, 0x00, 0x00 }, { 0xaa, 0x00, 0x00 }, { 0x00, 0xaa, 0x00 },
            { 0xaa, 0x55, 0x00 }, { 0x00, 0x00, 0xaa }, { 0xaa, 0x00, 0xaa },
            { 0x00, 0xaa, 0xaa }, { 0xaa, 0xaa, 0xaa }, { 0x55, 0x55, 0x55 },
            { 0xff, 0x55, 0x55 }, { 0x55, 0xff, 0x55 }, { 0xff, 0xff, 0x55 },
            { 0x55, 0x55, 0xff }, { 0xff, 0x55, 0xff }, { 0x55, 0xff, 0xff },
            { 0xff, 0xff, 0xff },
        };

        colors[i] = fb_color(fb, rgb[i][0], rgb[i][1], rgb[i][2]);
    }

    int err = fb_surface_init(&surface, fb);

    if (err != E_OK)
        return err;
    fb_surface_fill(&surface, 0, 0, surface.width, surface.height, colors[0]);
    pending_scroll = 0;
    cursor_drawn_y = -1;
    mark_all();
    return E_OK;
}

void fbcon_init(void)
{
    struct fb_t *primary = fb_primary();
    char arg[8];

    if (!primary)
        return;
    if (kbootarg("fbcon", arg, sizeof arg) && strcmp(arg, "off") == 0) {
        kprintf("fbcon: off (fbcon=off), staying on obp output\n");
        return;
    }
    fb = primary;
    if (build() != E_OK) {
        kprintf("fbcon: no memory for %ux%u\n", fb->width, fb->height);
        fb = nullptr;
        return;
    }
    ready = 1;
    semaphore_init(&wake, 0, 1);
    task = task_create("fbcon", fbcon_task, nullptr, TASK_PRIORITY_SYSTEM);

    kprintf("fbcon: %s, %ux%u cells\n", fb->name, cols, rows);
    mute_after_frame = prom_stdout_package() == fb->node;
    active = 1;
    kprintf_attach_console(fbcon_write, 0);
    kprintf("u5 console on %s (%s %ux%ux%u)\n", fb->name, fb->driver,
            fb->width, fb->height, fb->bpp);
}

void fbcon_pause(struct fb_t *which)
{
    if (which != fb || !fb)
        return;
    mutex_lock(&lock);
    ready = 0;
    fb_surface_free(&surface);
}

void fbcon_resume(struct fb_t *which)
{
    if (which != fb || !fb)
        return;
    if (build() != E_OK) {
        mutex_unlock(&lock);
        kprintf("fbcon: no memory for the new mode, console off\n");
        return;
    }
    ready = 1;
    flush();
    mutex_unlock(&lock);
}

void fbcon_hold(void)
{
    if (fb)
        mutex_lock(&lock);
}

void fbcon_release(void)
{
    if (!fb)
        return;
    if (ready) {
        fb_surface_dirty(&surface, 0, 0, surface.width, surface.height);
        flush();
    }
    mutex_unlock(&lock);
}

void fbcon_print(void)
{
    if (!fb || !ready) {
        kprintf("fbcon: off\n");
        return;
    }
    kprintf("fbcon: %s, %ux%u cells, cursor %u,%u, %lu flushes, %lu lines "
            "scrolled, %lu bytes dropped\n", fb->name, cols, rows, cur_x, cur_y,
            flushes, scrolled_lines, ring_dropped);
}
