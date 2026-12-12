#include "shell.h"

#include <stdint.h>

#include "blk.h"
#include "console.h"
#include "cpu.h"
#include "dev.h"
#include "dmatest.h"
#include "errno.h"
#include "fb.h"
#include "fbcon.h"
#include "i8042.h"
#include "ide.h"
#include "kmalloc.h"
#include "input.h"
#include "irq.h"
#include "iommu.h"
#include "kprintf.h"
#include "lib.h"
#include "obp.h"
#include "payload.h"
#include "mmu.h"
#include "pci.h"
#include "pmm.h"
#include "su.h"
#include "sync.h"
#include "task.h"
#include "timer.h"
#include "trap.h"
#include "work.h"

#define LINE_MAX 80
#define ARGS_MAX 8

struct command_t {
    const char *name;
    const char *help;
    void (*run)(int argc, char **argv);
};

static const struct command_t commands[];

static void cmd_help(int argc, char **argv)
{
    for (const struct command_t *c = commands; c->name; c++)
        kprintf("  %s%s%s\n", c->name, "        " + strlen(c->name), c->help);
}

static void cmd_uptime(int argc, char **argv)
{
    uint64_t ms = timer_uptime_ms();

    kprintf("up %lu.%03lu s\n", ms / 1000, ms % 1000);
}

static void cmd_mem(int argc, char **argv)
{
    kprintf("%zu KiB free\n", pmm_free_count() * PAGE_SIZE >> 10);
}

static void cmd_echo(int argc, char **argv)
{
    for (int i = 1; i < argc; i++)
        kprintf("%s%s", argv[i], i + 1 < argc ? " " : "");
    kprintf("\n");
}

static void cmd_devs(int argc, char **argv)
{
    for (struct su_t *su = su_list(); su; su = su->next)
        kprintf("  su %lx  INO %x  %s, rx %lu, dropped %lu, errors %lu\n",
                su->base, su->ino, su_role_name(su->role), su->rx_bytes,
                su->rx_dropped, su->rx_errors);
    struct i8042_t *ctl = i8042_get();

    if (ctl)
        kprintf("  i8042 %lx  INO %x  keyboard, rx %lu, dropped %lu, errors %lu\n",
                ctl->base, ctl->ino, ctl->rx_bytes, ctl->rx_dropped,
                ctl->rx_errors);
}

static int hex_byte(const char *s)
{
    int v = 0;

    if (!*s || (s[1] && s[2]))
        return -1;
    for (; *s; s++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' :
                *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 :
                *s >= 'A' && *s <= 'F' ? *s - 'A' + 10 : -1;

        if (d < 0)
            return -1;
        v = v * 16 + d;
    }
    return v;
}

/* feeds set 1 bytes to the ps/2 keyboard driver: "kbdinject 23 a3" types h. */
static void cmd_kbdinject(int argc, char **argv)
{
    if (argc < 2) {
        kprintf("usage: kbdinject <hex byte>...\n");
        return;
    }
    for (int i = 1; i < argc; i++) {
        int b = hex_byte(argv[i]);
        int err;

        if (b < 0) {
            kprintf("kbdinject: %s is not a hex byte\n", argv[i]);
            return;
        }
        err = i8042_inject((uint8_t)b);
        if (err != E_OK) {
            kprintf("kbdinject: failed (%d)\n", err);
            return;
        }
    }
}

static void cmd_input(int argc, char **argv)
{
    uint64_t end = timer_uptime_ms() + 10000;
    struct input_event_t e;

    input_flush();
    kprintf("input events for 10 s (q to stop)\n");
    while (timer_uptime_ms() < end) {
        if (console_getc(0) == 'q')
            break;
        if (input_read(&e, 100) != E_OK)
            continue;
        if (e.type == INPUT_KEY)
            kprintf("%6u ms  key %02x %s\n", e.time_ms, e.code,
                    e.down ? "down" : "up");
        else
            kprintf("%6u ms  mouse dx %d dy %d buttons %c%c%c\n", e.time_ms,
                    e.dx, e.dy, e.buttons & INPUT_BUTTON_LEFT ? 'L' : '-',
                    e.buttons & INPUT_BUTTON_MIDDLE ? 'M' : '-',
                    e.buttons & INPUT_BUTTON_RIGHT ? 'R' : '-');
    }
}

static void cmd_dmesg(int argc, char **argv)
{
    klog_dump();
}

static void cmd_lsdev(int argc, char **argv)
{
    dev_print_tree();
}

/* "faulttest": bad tasks, each should be killed on its own while the rest carry on. */

static uint64_t misaligned_storage[2];

static void null_deref(void *arg)
{
    kprintf("bad: writing through a null pointer\n");
    *(volatile uint64_t *)arg = 1;
}

static void misaligned(void *arg)
{
    uint64_t value;

    /* in asm: gcc would split a load it can see is misaligned. */
    kprintf("bad: misaligned 8-byte load\n");
    __asm__ volatile("ldx [%1], %0"
                     : "=r"(value) : "r"((char *)misaligned_storage + 4));
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winfinite-recursion"
[[gnu::noinline]] static unsigned recurse(unsigned depth)
{
    unsigned r = recurse(depth + 1);

    __asm__ volatile("" : "+r"(r));     /* no turning it into a loop */
    return r + depth;
}
#pragma GCC diagnostic pop

static void overflow(void *arg)
{
    kprintf("bad: unbounded recursion\n");
    recurse(0);
}

static void cmd_faulttest(int argc, char **argv)
{
    task_create("null-deref", null_deref, nullptr, TASK_PRIORITY_NORMAL);
    task_create("misaligned", misaligned, nullptr, TASK_PRIORITY_NORMAL);
    task_create("overflow", overflow, nullptr, TASK_PRIORITY_NORMAL);
    task_sleep_ms(300);
    kprintf("shell: still here\n");
}

static void crasher(void *arg)
{
    kprintf("crash: writing through a null pointer\n");
    *(volatile int *)arg = 1;
}

static void cmd_crash(int argc, char **argv)
{
    task_create("crash", crasher, nullptr, TASK_PRIORITY_NORMAL);
    task_sleep_ms(200);
    kprintf("shell: still here\n");
}

static void cmd_lspci(int argc, char **argv)
{
    pci_print();
    iommu_print();
}

static void cmd_dmatest(int argc, char **argv)
{
    dmatest_run();
}

static int parse_u64(const char *s, uint64_t *out)
{
    unsigned base = 10;
    uint64_t v = 0;

    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
    }
    if (!*s)
        return -1;
    for (; *s; s++) {
        unsigned d = *s >= '0' && *s <= '9' ? (unsigned)(*s - '0') :
                     *s >= 'a' && *s <= 'f' ? (unsigned)(*s - 'a' + 10) :
                     *s >= 'A' && *s <= 'F' ? (unsigned)(*s - 'A' + 10) : 99;

        if (d >= base)
            return -1;
        v = v * base + d;
    }
    *out = v;
    return 0;
}

struct probe_opts_t {
    unsigned width;
    unsigned asi;
    uint64_t count;
};

/* b h w x: width; le: little-endian; c: cached; a number: count (peek only) */
static int probe_opts(int argc, char **argv, struct probe_opts_t *o, int want_count)
{
    int le = 0, cached = 0;

    o->width = 4;
    o->count = 1;
    for (int i = 0; i < argc; i++) {
        const char *a = argv[i];

        if (!a[1] && (a[0] == 'b' || a[0] == 'h' || a[0] == 'w' || a[0] == 'x'))
            o->width = a[0] == 'b' ? 1 : a[0] == 'h' ? 2 : a[0] == 'w' ? 4 : 8;
        else if (strcmp(a, "le") == 0)
            le = 1;
        else if (strcmp(a, "c") == 0)
            cached = 1;
        else if (!want_count || parse_u64(a, &o->count) || !o->count || o->count > 4096)
            return -1;
    }
    o->asi = cached ? (le ? ASI_PHYS_USE_EC_L : ASI_PHYS_USE_EC)
                    : (le ? ASI_PHYS_BYPASS_EC_E_L : ASI_PHYS_BYPASS_EC_E);
    return 0;
}

/* trap type 0 and no pci pio error: ok */
static int probe_check(const char *what, uint64_t pa, int tt)
{
    uint64_t pio = pci_pio_errors();

    if (tt == 0x032) {
        uint64_t afsr = ASI_READ(0, ASI_AFSR);
        uint64_t afar = ASI_READ(0, ASI_AFAR);

        ASI_WRITE(0, ASI_AFSR, afsr);
        kprintf("%s %lx: trap %03x (%s), afsr %lx afar %lx\n", what, pa, tt,
                trap_name((unsigned)tt), afsr, afar);
    } else if (tt)
        kprintf("%s %lx: trap %03x (%s)\n", what, pa, tt, trap_name((unsigned)tt));
    if (pio)
        kprintf("%s %lx: pci pio afsr %lx\n", what, pa, pio);
    return tt || pio;
}

static void print_width(unsigned width, uint64_t v)
{
    switch (width) {
    case 1: kprintf(" %02lx", v); break;
    case 2: kprintf(" %04lx", v); break;
    case 4: kprintf(" %08lx", v); break;
    default: kprintf(" %016lx", v); break;
    }
}

static void cmd_peek(int argc, char **argv)
{
    struct probe_opts_t o;
    uint64_t pa;

    if (argc < 2 || parse_u64(argv[1], &pa) || probe_opts(argc - 2, argv + 2, &o, 1)) {
        kprintf("usage: peek <paddr> [b|h|w|x] [count] [le] [c]\n");
        return;
    }
    if (pa & (o.width - 1)) {
        kprintf("peek: %lx is not %u-byte aligned\n", pa, o.width);
        return;
    }
    unsigned per_line = 16 / o.width;

    for (uint64_t i = 0; i < o.count; i++) {
        uint64_t a = pa + i * o.width, v;
        uint64_t flags = irq_save();
        int tt = probe_read(a, o.width, o.asi, &v);

        irq_restore(flags);
        if (tt) {
            kprintf(i ? "\n" : "");
            probe_check("peek", a, tt);
            return;
        }
        if (i % per_line == 0)
            kprintf("%s%011lx:", i ? "\n" : "", a);
        print_width(o.width, v);
        uint64_t pio = pci_pio_errors();

        if (pio) {
            kprintf("\npeek %lx: pci pio afsr %lx\n", a, pio);
            return;
        }
    }
    kprintf("\n");
}

static void cmd_poke(int argc, char **argv)
{
    struct probe_opts_t o;
    uint64_t pa, v;

    if (argc < 3 || parse_u64(argv[1], &pa) || parse_u64(argv[2], &v) ||
        probe_opts(argc - 3, argv + 3, &o, 0)) {
        kprintf("usage: poke <paddr> <value> [b|h|w|x] [le] [c]\n");
        return;
    }
    if (pa & (o.width - 1)) {
        kprintf("poke: %lx is not %u-byte aligned\n", pa, o.width);
        return;
    }
    if (o.width < 8 && v >> (o.width * 8)) {
        kprintf("poke: %lx does not fit in %u bytes\n", v, o.width);
        return;
    }
    uint64_t flags = irq_save();
    int tt = probe_write(pa, o.width, o.asi, v);

    irq_restore(flags);
    if (!probe_check("poke", pa, tt)) {
        kprintf("%011lx <-", pa);
        print_width(o.width, v);
        kprintf("\n");
    }
}

static int parse_bdf(const char *s, struct pci_dev_t *d)
{
    unsigned v[3] = { 0, 0, 0 }, n = 0, digits = 0;

    for (;; s++) {
        unsigned c = (unsigned char)*s;
        unsigned x = c >= '0' && c <= '9' ? c - '0' :
                     c >= 'a' && c <= 'f' ? c - 'a' + 10 :
                     c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;

        if (x < 16) {
            v[n] = v[n] * 16 + x;
            digits++;
        } else if (digits && ((n == 0 && c == ':') || (n == 1 && c == '.'))) {
            n++;
            digits = 0;
        } else if (!c && digits && n == 2)
            break;
        else
            return -1;
    }
    if (v[0] > 255 || v[1] > 31 || v[2] > 7)
        return -1;
    memset(d, 0, sizeof *d);
    d->bus = (uint8_t)v[0];
    d->dev = (uint8_t)v[1];
    d->fn = (uint8_t)v[2];
    return 0;
}

static uint32_t cfg_read(struct pci_dev_t *d, unsigned off, unsigned width)
{
    return width == 1 ? pci_cfg_read8(d, off) : width == 2 ? pci_cfg_read16(d, off)
                                                           : pci_cfg_read32(d, off);
}

static void cmd_pcicfg(int argc, char **argv)
{
    struct pci_dev_t d;
    uint64_t off, v = 0;
    unsigned width = 4;
    int write = 0;

    for (int i = 3; i < argc; i++) {
        const char *a = argv[i];

        if (!a[1] && (a[0] == 'b' || a[0] == 'h' || a[0] == 'w'))
            width = a[0] == 'b' ? 1 : a[0] == 'h' ? 2 : 4;
        else if (!write && parse_u64(a, &v) == 0)
            write = 1;
        else
            goto usage;
    }
    if (argc < 3 || parse_bdf(argv[1], &d) || parse_u64(argv[2], &off) || off > 0xff)
        goto usage;
    if (off & (width - 1)) {
        kprintf("pcicfg: offset %lx is not %u-byte aligned\n", off, width);
        return;
    }
    if (write && width < 4 && v >> (width * 8)) {
        kprintf("pcicfg: %lx does not fit in %u bytes\n", v, width);
        return;
    }
    if (write && v > 0xffffffff)
        goto usage;
    if (write) {
        if (width == 1)
            pci_cfg_write8(&d, (unsigned)off, (uint8_t)v);
        else if (width == 2)
            pci_cfg_write16(&d, (unsigned)off, (uint16_t)v);
        else
            pci_cfg_write32(&d, (unsigned)off, (uint32_t)v);
    }
    uint64_t pio = pci_pio_errors();
    uint32_t r = cfg_read(&d, (unsigned)off, width);

    pio |= pci_pio_errors();
    kprintf("%02x:%02x.%u+%02lx:", d.bus, d.dev, d.fn, off);
    print_width(width, r);
    kprintf("%s\n", pio ? "  (master abort: no device?)" : "");
    return;
usage:
    kprintf("usage: pcicfg <bus:dev.fn> <offset> [b|h|w] [value]   (hex bus/dev, e.g. 00:03.0)\n");
}

static struct blk_dev_t *arg_blk(const char *name)
{
    struct blk_dev_t *dev = blk_find(name);

    if (!dev)
        kprintf("%s: no such disk (see lsblk)\n", name);
    return dev;
}

/* standard crc-32 (zlib, python's zlib.crc32), for checking copied files */
static uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

static uint32_t payload_crc(const struct payload_file_t *f)
{
    uint8_t buf[512];
    uint32_t crc = 0;
    uint64_t off = 0;
    size_t n;

    while ((n = payload_read(f, off, buf, sizeof buf)) > 0) {
        crc = crc32_update(crc, buf, n);
        off += n;
    }
    return crc;
}

static void cmd_payload(int argc, char **argv)
{
    const struct payload_file_t *f;
    char buf[257];
    uint64_t off = 0;
    size_t n;

    if (argc < 2 || strcmp(argv[1], "-c") == 0) {
        int crc = argc > 1;

        if (!payload_count()) {
            kprintf("payload: empty\n");
            return;
        }
        for (unsigned i = 0; (f = payload_file(i)); i++) {
            static const char spaces[] = "            ";

            kprintf("  %s%s %8lu", f->name, spaces + strlen(f->name), f->size);
            if (crc)
                kprintf("  crc %08x", payload_crc(f));
            kprintf("\n");
        }
        return;
    }
    f = payload_find(argv[1]);
    if (!f) {
        kprintf("payload: no %s\n", argv[1]);
        return;
    }
    while ((n = payload_read(f, off, buf, sizeof buf - 1)) > 0) {
        for (size_t i = 0; i < n; i++)
            if ((buf[i] < 0x20 && buf[i] != '\n' && buf[i] != '\t') || buf[i] == 0x7f)
                buf[i] = '.';
        buf[n] = '\0';
        kprintf("%s", buf);
        off += n;
    }
}

static void cmd_lsblk(int argc, char **argv)
{
    blk_print();
}

static void cmd_ideinfo(int argc, char **argv)
{
    ide_print();
}

static void cmd_ideregs(int argc, char **argv)
{
    ide_regs();
}

static void hexdump(const uint8_t *p, unsigned n, uint64_t offset)
{
    for (unsigned i = 0; i < n; i += 16) {
        char ascii[17];

        kprintf("  %08lx ", offset + i);
        for (unsigned j = 0; j < 16; j++) {
            kprintf(" %02x", p[i + j]);
            ascii[j] = p[i + j] >= ' ' && p[i + j] < 0x7f ? (char)p[i + j] : '.';
        }
        ascii[16] = '\0';
        kprintf("  %s\n", ascii);
    }
}

/* "blkread hda 0 [count]": hex dump of sectors (count up to 16). */
static void cmd_blkread(int argc, char **argv)
{
    struct blk_dev_t *dev;
    uint64_t lba = 0, count = 1;
    uint8_t *buf;
    int err;

    if (argc < 2 || (argc > 2 && parse_u64(argv[2], &lba)) ||
        (argc > 3 && (parse_u64(argv[3], &count) || !count || count > 16))) {
        kprintf("usage: blkread <disk> [lba] [count, 1-16]\n");
        return;
    }
    dev = arg_blk(argv[1]);
    if (!dev)
        return;
    buf = kmalloc(count * dev->sector_size);
    if (!buf)
        return;
    err = blk_read(dev, lba, (unsigned)count, buf);
    if (err == E_OK)
        hexdump(buf, (unsigned)count * dev->sector_size, lba * dev->sector_size);
    else
        kprintf("blkread: failed (%d)\n", err);
    kfree(buf);
}

/* "blkfill hda 5 aa": overwrites one sector with a byte and reads it back. */
static void cmd_blkfill(int argc, char **argv)
{
    struct blk_dev_t *dev;
    uint64_t lba, value;
    uint8_t *buf;
    unsigned bad = 0;
    int err;

    if (argc != 4 || parse_u64(argv[2], &lba) || hex_byte(argv[3]) < 0) {
        kprintf("usage: blkfill <disk> <lba> <hex byte>   (destroys that sector)\n");
        return;
    }
    value = (uint64_t)hex_byte(argv[3]);
    dev = arg_blk(argv[1]);
    if (!dev)
        return;
    buf = kmalloc(dev->sector_size);
    if (!buf)
        return;
    memset(buf, (int)value, dev->sector_size);
    err = blk_write(dev, lba, 1, buf);
    if (err == E_OK) {
        memset(buf, ~(int)value, dev->sector_size);
        err = blk_read(dev, lba, 1, buf);
    }
    if (err == E_OK) {
        for (unsigned i = 0; i < dev->sector_size; i++)
            bad += buf[i] != (uint8_t)value;
        kprintf("blkfill: %s sector %lu = %02lx, read back %s\n", dev->name, lba, value,
                bad ? "WRONG" : "OK");
    } else {
        kprintf("blkfill: failed (%d)\n", err);
    }
    kfree(buf);
}

/* "blktest hda 100 300": write a tagged pattern, verify, restore */
static void cmd_blktest(int argc, char **argv)
{
    struct blk_dev_t *dev;
    uint64_t lba = 0, count = 256, bytes, start, ms;
    uint8_t *save, *buf;
    uint64_t bad = 0;
    int err;

    if (argc < 2 || (argc > 2 && parse_u64(argv[2], &lba)) ||
        (argc > 3 && (parse_u64(argv[3], &count) || !count || count > 2048))) {
        kprintf("usage: blktest <disk> [lba] [count, 1-2048]   (restores the data)\n");
        return;
    }
    dev = arg_blk(argv[1]);
    if (!dev)
        return;
    bytes = count * dev->sector_size;
    save = kmalloc(bytes);
    buf = kmalloc(bytes);
    if (!save || !buf) {
        kprintf("blktest: out of memory\n");
        goto out;
    }
    start = timer_uptime_ms();
    err = blk_read(dev, lba, (unsigned)count, save);
    ms = timer_uptime_ms() - start;
    if (err != E_OK) {
        kprintf("blktest: read failed (%d)\n", err);
        goto out;
    }
    kprintf("blktest: read %lu sectors in %lu ms\n", count, ms);
    for (uint64_t i = 0; i < bytes; i++)
        buf[i] = (uint8_t)((lba + i / dev->sector_size) * 31 + i * 7);
    start = timer_uptime_ms();
    err = blk_write(dev, lba, (unsigned)count, buf);
    ms = timer_uptime_ms() - start;
    if (err != E_OK) {
        kprintf("blktest: write failed (%d)\n", err);
        goto out;
    }
    kprintf("blktest: wrote %lu sectors in %lu ms\n", count, ms);
    memset(buf, 0, bytes);
    err = blk_read(dev, lba, (unsigned)count, buf);
    if (err == E_OK)
        for (uint64_t i = 0; i < bytes; i++)
            bad += buf[i] != (uint8_t)((lba + i / dev->sector_size) * 31 + i * 7);
    if (blk_write(dev, lba, (unsigned)count, save) != E_OK)
        kprintf("blktest: could not put the old data back\n");
    if (err != E_OK)
        kprintf("blktest: read back failed (%d)\n", err);
    else
        kprintf("blktest: %s: %lu bad bytes, old data restored\n", bad ? "FAIL" : "PASS", bad);
out:
    if (save)
        kfree(save);
    if (buf)
        kfree(buf);
}

struct delay_work_t {
    struct work_t work;
    struct semaphore_t *done;
    uint64_t start, ran_ms;
};

static void delay_work(struct work_t *work)
{
    struct delay_work_t *d = (struct delay_work_t *)work;

    d->ran_ms = timer_uptime_ms();
    semaphore_signal(d->done);
}

static void cmd_lsirq(int argc, char **argv)
{
    irq_print();
}

static void cmd_delaytest(int argc, char **argv)
{
    struct semaphore_t never;
    uint64_t start = timer_uptime_ms();
    int err;

    semaphore_init(&never, 0, 1);

    for (int i = 0; i < 1000; i++)
        udelay(1000);
    kprintf("udelay(1000) x 1000: %lu ms by the tick\n", timer_uptime_ms() - start);
    start = timer_uptime_ms();
    err = semaphore_wait(&never, 50);
    kprintf("semaphore_wait 50 ms: %s after %lu ms\n",
            err == E_TIMEOUT ? "E_TIMEOUT" : "unexpected", timer_uptime_ms() - start);

    struct delay_work_t later = { .done = &never, .start = timer_uptime_ms() };
    struct work_t dropped;

    work_init(&later.work, delay_work);
    work_init(&dropped, delay_work);
    work_queue_delayed(&dropped, 20);
    work_queue_delayed(&later.work, 100);
    kprintf("work_cancel: %s\n", work_cancel(&dropped) ? "cancelled" : "not queued");
    err = semaphore_wait(&never, 1000);
    kprintf("delayed work 100 ms: %s after %lu ms\n", err == E_OK ? "ran" : "never ran",
            later.ran_ms - later.start);
}

static void cmd_fbinfo(int argc, char **argv)
{
    fb_print();
    fbcon_print();
}

static unsigned parse_dec(const char **p)
{
    unsigned v = 0;

    while (**p >= '0' && **p <= '9')
        v = v * 10 + (unsigned)(*(*p)++ - '0');
    return v;
}

static void cmd_fbmode(int argc, char **argv)
{
    struct fb_t *fb = fb_primary();
    const char *p = argc > 1 ? argv[1] : "";
    unsigned w, h, bpp;

    if (!fb) {
        kprintf("no framebuffer\n");
        return;
    }
    w = parse_dec(&p);
    h = *p == 'x' ? (p++, parse_dec(&p)) : 0;
    bpp = *p == 'x' ? (p++, parse_dec(&p)) : fb->bpp;
    if (!w || !h || *p) {
        kprintf("usage: fbmode WxH[xBPP], e.g. fbmode 800x600x16\n");
        return;
    }
    int err = fb_set_mode(fb, w, h, bpp);

    if (err != E_OK)
        kprintf("fbmode: %ux%ux%u: error %d\n", w, h, bpp, err);
    else
        kprintf("%s: %ux%u, %u bpp, stride %u\n", fb->name, fb->width,
                fb->height, fb->bpp, fb->stride);
}

static void row_put(uint8_t *line, uint32_t bpp, uint32_t x, uint32_t c)
{
    if (bpp == 32)
        ((uint32_t *)line)[x] = c;
    else if (bpp == 16)
        ((uint16_t *)line)[x] = (uint16_t)c;
    else
        line[x] = (uint8_t)c;
}

/*
 * "fbtest": colour bars and ramps. only 6 distinct lines (edge, bars, 4
 * ramps): draw each once in ram, then copy them out line by line.
 */
static void cmd_fbtest(int argc, char **argv)
{
    static const uint8_t bars[8][3] = {
        { 255, 255, 255 }, { 255, 255, 0 }, { 0, 255, 255 }, { 0, 255, 0 },
        { 255, 0, 255 }, { 255, 0, 0 }, { 0, 0, 255 }, { 0, 0, 0 },
    };
    struct fb_t *fb = fb_primary();
    unsigned secs = argc > 1 ? (unsigned)argv[1][0] - '0' : 3;

    if (!fb) {
        kprintf("no framebuffer\n");
        return;
    }
    if (secs > 9)
        secs = 3;

    size_t stride = fb->stride;
    uint64_t pages = pages_for(stride * 6);
    uint64_t phys = pmm_alloc_pages(pages);

    if (!phys) {
        kprintf("fbtest: no memory\n");
        return;
    }
    uint8_t *buf = phys_to_virt(phys);
    uint32_t white = fb_color(fb, 255, 255, 255), w = fb->width;

    memset(buf, 0, stride * 6);
    for (uint32_t x = 0; x < w; x++) {
        int edge = x < 2 || x >= w - 2;
        const uint8_t *b = bars[x * 8 / w];
        uint8_t v = (uint8_t)(x * 255 / (w - 1));

        row_put(buf, fb->bpp, x, white);
        row_put(buf + stride, fb->bpp, x, edge ? white : fb_color(fb, b[0], b[1], b[2]));
        for (unsigned band = 0; band < 4; band++)
            row_put(buf + stride * (2 + band), fb->bpp, x, edge ? white :
                    fb_color(fb, band == 0 || band == 3 ? v : 0,
                             band == 1 || band == 3 ? v : 0,
                             band == 2 || band == 3 ? v : 0));
    }

    fbcon_hold();
    uint64_t t0 = timer_uptime_ms();
    uint32_t h = fb->height, half = h / 2;

    for (uint32_t y = 0; y < h; y++) {
        unsigned which = y < 2 || y >= h - 2 ? 0 :
                         y < half ? 1 : 2 + (y - half) * 4 / (h - half);

        fb_copy_to_card((uint8_t *)fb->pixels + (size_t)y * stride,
                        buf + stride * which, stride);
    }
    uint64_t t1 = timer_uptime_ms();

    pmm_free_pages(phys, pages);
    task_sleep_ms(secs * 1000);
    fbcon_release();
    kprintf("fbtest: %ux%u drawn in %lu ms\n", fb->width, fb->height, t1 - t0);
}

static void cmd_exit(int argc, char **argv)
{
    kprintf_loud(1);
    kprintf("back to OBP\n");
    prom_exit();
}

static const struct command_t commands[] = {
    { "help",   "this list",                         cmd_help },
    { "uptime", "time since boot",                   cmd_uptime },
    { "mem",    "free memory",                       cmd_mem },
    { "echo",   "print the arguments",               cmd_echo },
    { "devs",   "the serial and keyboard ports and their counters", cmd_devs },
    { "kbdinject", "send set 1 bytes as if typed on the PS/2 keyboard", cmd_kbdinject },
    { "lsdev",  "the OBP device tree, with addresses and INOs", cmd_lsdev },
    { "dmesg",  "the kernel log",                    cmd_dmesg },
    { "input",  "show key and mouse events",         cmd_input },
    { "crash",  "start a task that faults",          cmd_crash },
    { "faulttest", "null pointer, misaligned load and stack overflow tasks", cmd_faulttest },
    { "lspci",  "PCI functions, their BARs and INOs, and the IOMMU", cmd_lspci },
    { "dmatest", "read hda sector 0 and check tools/mkdmatest.py's pattern", cmd_dmatest },
    { "payload", "install payload files (-c: with crc32), or print one: payload [-c | name]", cmd_payload },
    { "lsblk",  "disks found (hda..hdd)",            cmd_lsblk },
    { "peek",   "read physical memory: peek <paddr> [b|h|w|x] [count] [le] [c]", cmd_peek },
    { "poke",   "write physical memory: poke <paddr> <value> [b|h|w|x] [le] [c]", cmd_poke },
    { "pcicfg", "PCI config space: pcicfg <bus:dev.fn> <offset> [b|h|w] [value]", cmd_pcicfg },
    { "ideinfo", "IDE channels and their counters",  cmd_ideinfo },
    { "ideregs", "CMD646 timing registers and drive DMA modes", cmd_ideregs },
    { "blkread", "hex dump of disk sectors: blkread hda [lba] [count]", cmd_blkread },
    { "blkfill", "overwrite one sector: blkfill hda <lba> <hex byte>", cmd_blkfill },
    { "blktest", "write, verify, restore: blktest hda [lba] [count]", cmd_blktest },
    { "delaytest", "check udelay, a semaphore timeout and delayed work", cmd_delaytest },
    { "lsirq",  "registered INOs and their interrupt counts", cmd_lsirq },
    { "fbinfo", "framebuffers and the framebuffer console", cmd_fbinfo },
    { "fbmode", "change the screen mode: fbmode 800x600[x16]", cmd_fbmode },
    { "fbtest", "draw a test pattern for [secs] seconds", cmd_fbtest },
    { "exit",   "return to the ok prompt",           cmd_exit },
    { },
};

static int read_line(char *line)
{
    size_t len = 0;

    for (;;) {
        int c = console_getc(WAIT_FOREVER);

        if (c == '\n') {
            console_puts("\n");
            line[len] = '\0';
            return (int)len;
        }
        if (c == '\b') {
            if (len) {
                len--;
                console_puts("\b \b");
            }
        } else if (c == 0x15) {         /* ctrl-u */
            while (len) {
                len--;
                console_puts("\b \b");
            }
        } else if (c >= ' ' && c < 0x7f && len < LINE_MAX - 1) {
            char ch = (char)c;

            line[len++] = ch;
            console_write(&ch, 1);
        }
    }
}

static int split(char *line, char **argv)
{
    int argc = 0;

    while (*line && argc < ARGS_MAX) {
        while (*line == ' ' || *line == '\t')
            *line++ = '\0';
        if (!*line)
            break;
        argv[argc++] = line;
        while (*line && *line != ' ' && *line != '\t')
            line++;
    }
    return argc;
}

static void shell_task(void *arg)
{
    char line[LINE_MAX];
    char *argv[ARGS_MAX];

    kprintf("\nu5 shell; type help\n");
    for (;;) {
        console_puts("u5> ");
        read_line(line);

        int argc = split(line, argv);
        const struct command_t *c;

        if (argc == 0)
            continue;
        for (c = commands; c->name; c++)
            if (strcmp(c->name, argv[0]) == 0)
                break;
        if (c->name)
            c->run(argc, argv);
        else
            kprintf("%s: no such command\n", argv[0]);
    }
}

void shell_start(void)
{
    task_create("shell", shell_task, nullptr, TASK_PRIORITY_NORMAL);
}
