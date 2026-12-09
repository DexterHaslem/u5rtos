#include "shell.h"

#include <stdint.h>

#include "console.h"
#include "dev.h"
#include "dmatest.h"
#include "errno.h"
#include "i8042.h"
#include "input.h"
#include "iommu.h"
#include "kprintf.h"
#include "lib.h"
#include "obp.h"
#include "mmu.h"
#include "pci.h"
#include "pmm.h"
#include "su.h"
#include "sync.h"
#include "task.h"
#include "timer.h"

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

/* Feeds set 1 bytes to the PS/2 keyboard driver: "kbdinject 23 a3" types h. */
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

/* Shows input events until the time is up or q is typed. */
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

    /* In asm: gcc would split a load it can see is misaligned. */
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

/* udelay against the scheduler tick, and a semaphore timeout. */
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
}

static void cmd_exit(int argc, char **argv)
{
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
    { "dmatest", "read IDE sector 0 by bus-master DMA through the IOMMU", cmd_dmatest },
    { "delaytest", "check udelay and a semaphore timeout", cmd_delaytest },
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
        } else if (c == 0x15) {         /* Ctrl-U */
            while (len) {
                len--;
                console_puts("\b \b");
            }
        } else if (c >= ' ' && c < 0x7f && len < LINE_MAX - 1) {
            char ch = (char)c;

            line[len++] = ch;
            console_write(&ch, 1);
        }
        /* anything else (escape sequences, other controls) is ignored */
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
