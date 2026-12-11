#include "kprintf.h"

#include "cpu.h"
#include "lib.h"
#include "obp.h"
#include "timer.h"

#define LINE_MAX 256
#define KLOG_SIZE 16384         /* power of two */
#define SHOWN_SIZE 4096         /* power of two */

static char klog[KLOG_SIZE];
static uint64_t klog_total;     /* bytes ever written; the ring holds the tail */
static int klog_at_line_start;
static int verbose;
static void (*second_console)(const char *buf, size_t len);
static int prom_muted, panicking, loud;
static char bootargs[128];
static char shown[SHOWN_SIZE];  /* the tail of what went to the consoles */
static uint64_t shown_total;

static void out(const char *buf, size_t len)
{
    for (size_t i = 0; i < len; i++)
        shown[shown_total++ % SHOWN_SIZE] = buf[i];
    if (!prom_muted || panicking || loud)
        prom_write(buf, len);
    if (second_console && !panicking)
        second_console(buf, len);
}

/* the last max bytes shown, from a line start */
static void replay(void (*write)(const char *buf, size_t len), size_t max)
{
    uint64_t end = shown_total;
    uint64_t pos = end > SHOWN_SIZE ? end - SHOWN_SIZE : 0;

    if (end - pos > max) {
        pos = end - max;
        while (pos < end && shown[pos++ % SHOWN_SIZE] != '\n')
            ;
    }
    while (pos < end) {
        char chunk[128];
        size_t n = 0;

        while (n < sizeof chunk && pos < end)
            chunk[n++] = shown[pos++ % SHOWN_SIZE];
        write(chunk, n);
    }
}

/* a new console starts blank: give it what obp showed so far */
void kprintf_attach_console(void (*write)(const char *buf, size_t len), int mute_prom)
{
    uint64_t flags = irq_save();

    if (write && !second_console)
        replay(write, SHOWN_SIZE - 512);
    second_console = write;
    prom_muted = mute_prom;
    irq_restore(flags);
}

void kwrite(const char *buf, size_t len)
{
    uint64_t flags = irq_save();

    out(buf, len);
    irq_restore(flags);
}

static void klog_put(const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (klog_total == 0 || klog_at_line_start) {
            char stamp[24];
            uint64_t ms = timer_uptime_ms();
            size_t n = (size_t)fmt_snprintf(stamp, sizeof stamp, "[%5lu.%03lu] ",
                                            ms / 1000, ms % 1000);

            klog_at_line_start = 0;
            for (size_t j = 0; j < n && j < sizeof stamp; j++)
                klog[klog_total++ % KLOG_SIZE] = stamp[j];
        }
        klog[klog_total++ % KLOG_SIZE] = s[i];
        if (s[i] == '\n')
            klog_at_line_start = 1;
    }
}

void klog_init(void)
{
    uint32_t chosen = prom_finddevice("/chosen");

    memset(bootargs, 0, sizeof bootargs);
    prom_getprop(chosen, "bootargs", bootargs, sizeof bootargs - 1);
    for (const char *p = bootargs; *p; p++)
        if (strncmp(p, "debug", 5) == 0)
            verbose = 1;
}

/* key=value in the boot args: 1 and the value in buf if it's there */
int kbootarg(const char *key, char *buf, size_t len)
{
    size_t k = strlen(key);

    for (const char *p = bootargs; *p; p++) {
        size_t n = 0;

        if ((p != bootargs && p[-1] != ' ') || strncmp(p, key, k) != 0 || p[k] != '=')
            continue;
        for (p += k + 1; *p && *p != ' ' && n + 1 < len; p++)
            buf[n++] = *p;
        buf[n] = '\0';
        return 1;
    }
    return 0;
}

void kprintf_mute_prom(int mute)
{
    uint64_t flags = irq_save();

    prom_muted = mute;
    irq_restore(flags);
}

/* faults: also through obp, in case the screen console is what broke */
void kprintf_loud(int on)
{
    loud = on;
}

const char *kbootargs(void)
{
    return bootargs;
}

int kverbose(void)
{
    return verbose;
}

static void emit(int to_console, const char *fmt, va_list args)
{
    char buf[LINE_MAX];
    size_t len = (size_t)fmt_vsnprintf(buf, sizeof buf, fmt, args);
    uint64_t flags;

    if (len >= sizeof buf)
        len = sizeof buf - 1;
    flags = irq_save();
    klog_put(buf, len);
    if (to_console)
        out(buf, len);
    irq_restore(flags);
}

void kvprintf(const char *fmt, va_list args)
{
    emit(1, fmt, args);
}

void kprintf(const char *fmt, ...)
{
    va_list args;

    va_start(args, fmt);
    emit(1, fmt, args);
    va_end(args);
}

void kdebug(const char *fmt, ...)
{
    va_list args;

    va_start(args, fmt);
    emit(verbose, fmt, args);
    va_end(args);
}

void klog_dump(void)
{
    uint64_t pos = klog_total > KLOG_SIZE ? klog_total - KLOG_SIZE : 0;

    for (;;) {
        char chunk[128];
        size_t n = 0;
        uint64_t flags = irq_save();

        if (klog_total - pos > KLOG_SIZE)       /* overrun while printing */
            pos = klog_total - KLOG_SIZE;
        while (n < sizeof chunk && pos < klog_total)
            chunk[n++] = klog[pos++ % KLOG_SIZE];
        irq_restore(flags);
        if (n == 0)
            break;
        kwrite(chunk, n);
    }
}

void panic(const char *fmt, ...)
{
    va_list args;

    irq_disable();
    if (panicking++)
        prom_exit_now();
    /* the screen console won't flush again: show obp what led here */
    if (prom_muted) {
        prom_write("\n-- last output --\n", 19);
        replay(prom_write, 2048);
    }
    kprintf("panic: ");
    va_start(args, fmt);
    kvprintf(fmt, args);
    va_end(args);
    kprintf("\n");
    prom_exit();
}
