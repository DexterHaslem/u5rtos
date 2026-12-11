#include "kprintf.h"

#include "cpu.h"
#include "lib.h"
#include "obp.h"
#include "timer.h"

#define LINE_MAX 256
#define KLOG_SIZE 16384         /* power of two */

static char klog[KLOG_SIZE];
static uint64_t klog_total;     /* bytes ever written; the ring holds the tail */
static int klog_at_line_start;
static int verbose;
static void (*second_console)(const char *buf, size_t len);
static int prom_muted, panicking;

static void out(const char *buf, size_t len)
{
    if (!prom_muted || panicking)
        prom_write(buf, len);
    if (second_console && !panicking)
        second_console(buf, len);
}

void kprintf_attach_console(void (*write)(const char *buf, size_t len), int mute_prom)
{
    uint64_t flags = irq_save();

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
    char args[128] = { 0 };
    uint32_t chosen = prom_finddevice("/chosen");

    prom_getprop(chosen, "bootargs", args, sizeof args - 1);
    for (const char *p = args; *p; p++)
        if (strncmp(p, "debug", 5) == 0)
            verbose = 1;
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
    panicking = 1;
    kprintf("panic: ");
    va_start(args, fmt);
    kvprintf(fmt, args);
    va_end(args);
    kprintf("\n");
    prom_exit();
}
