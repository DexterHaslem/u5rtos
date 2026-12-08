#include "console.h"

#include "dev.h"
#include "errno.h"
#include "kprintf.h"
#include "lib.h"
#include "obp.h"
#include "queue.h"
#include "su.h"
#include "task.h"

#define CONSOLE_INPUT_LEN 128
#define MAX_OWNED 4
#define PROM_POLL_MS 20

static struct queue_t input;
static char input_storage[CONSOLE_INPUT_LEN];
static uint32_t owned[MAX_OWNED];
static unsigned owned_count;

void console_init(void)
{
    queue_init(&input, input_storage, 1, CONSOLE_INPUT_LEN);
}

void console_write(const char *buf, size_t len)
{
    prom_write(buf, len);
}

void console_puts(const char *s)
{
    console_write(s, strlen(s));
}

/* Terminals send CR for Enter and DEL for Backspace. */
void console_input(char c)
{
    if (c == '\r')
        c = '\n';
    else if (c == 0x7f)
        c = '\b';
    queue_send(&input, &c, 0);
}

int console_getc(uint64_t timeout_ms)
{
    char c;
    int err = queue_receive(&input, &c, timeout_ms);

    return err == E_OK ? (unsigned char)c : err;
}

static void tty_task(void *arg)
{
    struct su_t *su = arg;

    for (;;) {
        int c = su_getc(su, WAIT_FOREVER);

        if (c >= 0)
            console_input((char)c);
    }
}

void console_attach_tty(struct su_t *su)
{
    task_create("tty", tty_task, su, TASK_PRIORITY_SYSTEM);
}

void console_note_input_node(uint32_t node)
{
    if (owned_count < MAX_OWNED)
        owned[owned_count++] = node;
}

/*
 * OBP's input is a device we have no driver for (on the Ultra 5, ttya on
 * the SAB82532): ask OBP for what it has buffered, now and then.
 */
static void prom_poll_task(void *arg)
{
    char buf[16];

    for (;;) {
        int n = prom_read(buf, sizeof buf);

        for (int i = 0; i < n; i++)
            console_input(buf[i]);
        task_sleep_ms(PROM_POLL_MS);
    }
}

void console_start(void)
{
    uint32_t stdin_node = prom_stdin_package();

    for (unsigned i = 0; i < owned_count; i++)
        if (owned[i] == stdin_node)
            return;
    /*
     * An su keyboard we failed to drive: OBP reading it would steal bytes.
     * Any other keyboard (QEMU's PS/2 kb_ps2, which a real Ultra 5 doesn't
     * have) is OBP's alone, so poll it.
     */
    char name[16];

    dev_name(stdin_node, name, sizeof name);
    if (dev_has_prop(stdin_node, "keyboard") &&
        (strcmp(name, "su") == 0 || strcmp(name, "su_pnp") == 0))
        return;
    kprintf("console: reading OBP's input device\n");
    task_create("prom-in", prom_poll_task, nullptr, TASK_PRIORITY_NORMAL);
}
