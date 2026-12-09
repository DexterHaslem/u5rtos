#include "i8042.h"

#include "console.h"
#include "cpu.h"
#include "dev.h"
#include "driver.h"
#include "errno.h"
#include "input.h"
#include "irq.h"
#include "kprintf.h"
#include "obp.h"
#include "task.h"
#include "timer.h"

/* Registers, from "reg": data at +0, status (read) and command (write) at +4. */
#define DATA   0
#define STATUS 4
#define CMD    4

#define STATUS_OUT_FULL 0x01    /* a byte waits in DATA */
#define STATUS_IN_FULL  0x02    /* the controller has not taken our last byte */
#define STATUS_AUX      0x20    /* the waiting byte is from port 2 */
#define STATUS_TIMEOUT  0x40
#define STATUS_PARITY   0x80

#define CONFIG_PORT1_IRQ   0x01
#define CONFIG_PORT2_IRQ   0x02
#define CONFIG_TRANSLATE   0x40 /* set 2 from the keyboard, set 1 to us */

/* Controller commands. */
#define CMD_READ_CONFIG     0x20
#define CMD_WRITE_CONFIG    0x60
#define CMD_DISABLE_PORT2   0xa7
#define CMD_SELF_TEST       0xaa
#define CMD_TEST_PORT1      0xab
#define CMD_DISABLE_PORT1   0xad
#define CMD_ENABLE_PORT1    0xae
#define CMD_WRITE_PORT1_OUT 0xd2

/* Keyboard commands. */
#define KBD_CMD_LEDS  0xed      /* then a mask of KBD_LED_* */
#define KBD_CMD_RESET 0xff

#define KBD_LED_CAPS 0x04

/* Replies. */
#define REPLY_SELF_TEST_OK 0x55
#define REPLY_PORT_TEST_OK 0x00
#define REPLY_ACK          0xfa
#define REPLY_BAT_OK       0xaa
#define REPLY_BAT_FAIL     0xfc
#define REPLY_RESEND       0xfe
#define REPLY_OVERRUN      0xff /* also 0x00 */

/* Self test and keyboard reset can take hundreds of ms on real hardware. */
#define TIMEOUT_MS 500

/* Set 1 prefixes. */
#define SC_EXTENDED 0xe0
#define SC_PAUSE    0xe1        /* E1 1D 45 E1 9D C5, and no release */
#define SC_RELEASE  0x80

/* key numbers, set 1 codes, w e0 to 96+. matches evdev atm */
#define KEY_ESC       0x01
#define KEY_CTRL_L    0x1d
#define KEY_SHIFT_L   0x2a
#define KEY_SHIFT_R   0x36
#define KEY_ALT_L     0x38
#define KEY_CAPS_LOCK 0x3a
#define KEY_KP_ENTER  96
#define KEY_CTRL_R    97
#define KEY_KP_SLASH  98
#define KEY_ALT_R     100
#define KEY_UP        103
#define KEY_LEFT      105
#define KEY_RIGHT     106
#define KEY_DOWN      108
#define KEY_DELETE    111
#define KEY_COUNT     128

/* US layout, by key number. The keypad always types digits. */
static const char keymap_plain[KEY_COUNT] = {
    [0x01] = '\033',
    [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4', [0x06] = '5',
    [0x07] = '6', [0x08] = '7', [0x09] = '8', [0x0a] = '9', [0x0b] = '0',
    [0x0c] = '-', [0x0d] = '=', [0x0e] = '\b', [0x0f] = '\t',
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r', [0x14] = 't',
    [0x15] = 'y', [0x16] = 'u', [0x17] = 'i', [0x18] = 'o', [0x19] = 'p',
    [0x1a] = '[', [0x1b] = ']', [0x1c] = '\n',
    [0x1e] = 'a', [0x1f] = 's', [0x20] = 'd', [0x21] = 'f', [0x22] = 'g',
    [0x23] = 'h', [0x24] = 'j', [0x25] = 'k', [0x26] = 'l',
    [0x27] = ';', [0x28] = '\'', [0x29] = '`', [0x2b] = '\\',
    [0x2c] = 'z', [0x2d] = 'x', [0x2e] = 'c', [0x2f] = 'v', [0x30] = 'b',
    [0x31] = 'n', [0x32] = 'm', [0x33] = ',', [0x34] = '.', [0x35] = '/',
    [0x37] = '*', [0x39] = ' ',
    [0x47] = '7', [0x48] = '8', [0x49] = '9', [0x4a] = '-',
    [0x4b] = '4', [0x4c] = '5', [0x4d] = '6', [0x4e] = '+',
    [0x4f] = '1', [0x50] = '2', [0x51] = '3', [0x52] = '0', [0x53] = '.',
    [KEY_KP_ENTER] = '\n', [KEY_KP_SLASH] = '/', [KEY_DELETE] = '\177',
};

static const char keymap_shifted[KEY_COUNT] = {
    [0x01] = '\033',
    [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$', [0x06] = '%',
    [0x07] = '^', [0x08] = '&', [0x09] = '*', [0x0a] = '(', [0x0b] = ')',
    [0x0c] = '_', [0x0d] = '+', [0x0e] = '\b', [0x0f] = '\t',
    [0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R', [0x14] = 'T',
    [0x15] = 'Y', [0x16] = 'U', [0x17] = 'I', [0x18] = 'O', [0x19] = 'P',
    [0x1a] = '{', [0x1b] = '}', [0x1c] = '\n',
    [0x1e] = 'A', [0x1f] = 'S', [0x20] = 'D', [0x21] = 'F', [0x22] = 'G',
    [0x23] = 'H', [0x24] = 'J', [0x25] = 'K', [0x26] = 'L',
    [0x27] = ':', [0x28] = '"', [0x29] = '~', [0x2b] = '|',
    [0x2c] = 'Z', [0x2d] = 'X', [0x2e] = 'C', [0x2f] = 'V', [0x30] = 'B',
    [0x31] = 'N', [0x32] = 'M', [0x33] = '<', [0x34] = '>', [0x35] = '?',
    [0x37] = '*', [0x39] = ' ',
    [0x47] = '7', [0x48] = '8', [0x49] = '9', [0x4a] = '-',
    [0x4b] = '4', [0x4c] = '5', [0x4d] = '6', [0x4e] = '+',
    [0x4f] = '1', [0x50] = '2', [0x51] = '3', [0x52] = '0', [0x53] = '.',
    [KEY_KP_ENTER] = '\n', [KEY_KP_SLASH] = '/', [KEY_DELETE] = '\177',
};

/* E0 xx to key number; 0 for the ones we drop (E0 2A / E0 36 fake shifts). */
static uint8_t extended_key(uint8_t sc)
{
    switch (sc) {
    case 0x1c: return KEY_KP_ENTER;
    case 0x1d: return KEY_CTRL_R;
    case 0x35: return KEY_KP_SLASH;
    case 0x37: return 99;       /* sysrq */
    case 0x38: return KEY_ALT_R;
    case 0x47: return 102;      /* home */
    case 0x48: return KEY_UP;
    case 0x49: return 104;      /* page up */
    case 0x4b: return KEY_LEFT;
    case 0x4d: return KEY_RIGHT;
    case 0x4f: return 107;      /* end */
    case 0x50: return KEY_DOWN;
    case 0x51: return 109;      /* page down */
    case 0x52: return 110;      /* insert */
    case 0x53: return KEY_DELETE;
    case 0x5b: return 125;      /* left meta */
    case 0x5c: return 126;      /* right meta */
    case 0x5d: return 127;      /* menu */
    default:   return 0;
    }
}

/* The keyboard side, owned by the task. */
struct kbd_t {
    struct i8042_t *ctl;
    unsigned extended;          /* saw E0 */
    unsigned skip;              /* bytes left of a pause sequence */
    int pending_leds;           /* LED mask to send on the next ACK, or -1 */
    uint8_t down[KEY_COUNT / 8];
    unsigned shift_l, shift_r, ctrl_l, ctrl_r, alt_l, alt_r, caps;
};

static struct i8042_t controller;
static struct i8042_t *found;

static uint8_t rd(struct i8042_t *ctl, unsigned reg)
{
    return phys_read8(ctl->base + reg);
}

static void wr(struct i8042_t *ctl, unsigned reg, uint8_t v)
{
    phys_write8(ctl->base + reg, v);
}

/* spins on status mask, timer tick has to be running */
static int wait_status(struct i8042_t *ctl, uint8_t mask, uint8_t want)
{
    uint64_t end = timer_ticks() + timer_ms_to_ticks(TIMEOUT_MS);

    while ((rd(ctl, STATUS) & mask) != want)
        if (timer_ticks() >= end)
            return E_TIMEOUT;
    return E_OK;
}

static int send_cmd(struct i8042_t *ctl, uint8_t cmd)
{
    int err = wait_status(ctl, STATUS_IN_FULL, 0);

    if (err == E_OK)
        wr(ctl, CMD, cmd);
    return err;
}

/* To the keyboard, or the argument of the last controller command. */
static int send_data(struct i8042_t *ctl, uint8_t v)
{
    int err = wait_status(ctl, STATUS_IN_FULL, 0);

    if (err == E_OK)
        wr(ctl, DATA, v);
    return err;
}

/* Polled: only while the port's interrupt is off. */
static int read_data(struct i8042_t *ctl)
{
    int err = wait_status(ctl, STATUS_OUT_FULL, STATUS_OUT_FULL);

    return err == E_OK ? rd(ctl, DATA) : err;
}

static int cmd_read(struct i8042_t *ctl, uint8_t cmd)
{
    int err = send_cmd(ctl, cmd);

    return err == E_OK ? read_data(ctl) : err;
}

static int cmd_write(struct i8042_t *ctl, uint8_t cmd, uint8_t v)
{
    int err = send_cmd(ctl, cmd);

    return err == E_OK ? send_data(ctl, v) : err;
}


/* todo: port2 is off and bytes discarded */
static void i8042_interrupt(void *ctx)
{
    struct i8042_t *ctl = ctx;

    for (uint8_t status; (status = rd(ctl, STATUS)) & STATUS_OUT_FULL;) {
        uint8_t byte = rd(ctl, DATA);

        if (status & (STATUS_TIMEOUT | STATUS_PARITY)) {
            ctl->rx_errors++;
            continue;
        }
        if (status & STATUS_AUX)
            continue;
        ctl->rx_bytes++;
        if (ring_put(&ctl->rx, byte))
            semaphore_signal(&ctl->rx_ready);
        else
            ctl->rx_dropped++;
    }
}

/* The next byte from the keyboard, or E_TIMEOUT. Only the task reads. */
static int kbd_getc(struct i8042_t *ctl, uint64_t timeout_ms)
{
    uint8_t byte = 0;
    int err = semaphore_wait(&ctl->rx_ready, timeout_ms);

    if (err != E_OK)
        return err;
    ring_get(&ctl->rx, &byte);
    return byte;
}

static int kbd_send(struct i8042_t *ctl, uint8_t byte)
{
    mutex_lock(&ctl->lock);
    int err = send_data(ctl, byte);
    mutex_unlock(&ctl->lock);
    return err;
}

int i8042_inject(uint8_t byte)
{
    struct i8042_t *ctl = found;

    if (!ctl)
        return E_NODEV;
    mutex_lock(&ctl->lock);
    int err = cmd_write(ctl, CMD_WRITE_PORT1_OUT, byte);
    mutex_unlock(&ctl->lock);
    return err;
}

struct i8042_t *i8042_get(void)
{
    return found;
}

/* The keyboard answers the command byte with an ACK; the mask follows it. */
static void set_leds(struct kbd_t *kbd)
{
    kbd->pending_leds = kbd->caps ? KBD_LED_CAPS : 0;
    kbd_send(kbd->ctl, KBD_CMD_LEDS);
}

static int is_down(const struct kbd_t *kbd, unsigned key)
{
    return !!(kbd->down[key / 8] & 1u << (key & 7));
}

static void type_chars(const char *s)
{
    while (*s)
        console_input(*s++);
}

static char to_char(const struct kbd_t *kbd, unsigned key)
{
    unsigned shift = kbd->shift_l || kbd->shift_r;
    char c = shift ? keymap_shifted[key] : keymap_plain[key];

    if (kbd->caps && c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    else if (kbd->caps && c >= 'A' && c <= 'Z')
        c += 'a' - 'A';
    if ((kbd->ctrl_l || kbd->ctrl_r) &&
        ((c >= 'a' && c <= 'z') || (c >= '@' && c <= '_')))
        c &= 0x1f;
    return c;
}

/* note typematic repeats hit this along w press/release */
static void key(struct kbd_t *kbd, unsigned key, int down)
{
    uint8_t bit = 1u << (key & 7);
    int repeat = down && is_down(kbd, key);

    if (!down && !is_down(kbd, key))
        return;
    kbd->down[key / 8] = down ? kbd->down[key / 8] | bit : kbd->down[key / 8] & ~bit;
    if (!repeat)
        input_report(&(struct input_event_t){
            .type = INPUT_KEY, .code = (uint8_t)key, .down = (uint8_t)down });

    switch (key) {
    case KEY_SHIFT_L: kbd->shift_l = down; return;
    case KEY_SHIFT_R: kbd->shift_r = down; return;
    case KEY_CTRL_L:  kbd->ctrl_l = down; return;
    case KEY_CTRL_R:  kbd->ctrl_r = down; return;
    case KEY_ALT_L:   kbd->alt_l = down; return;
    case KEY_ALT_R:   kbd->alt_r = down; return;
    case KEY_CAPS_LOCK:
        if (down && !repeat) {
            kbd->caps = !kbd->caps;
            set_leds(kbd);
        }
        return;
    }
    if (!down)
        return;
    switch (key) {
    case KEY_UP:    type_chars("\033[A"); return;
    case KEY_DOWN:  type_chars("\033[B"); return;
    case KEY_RIGHT: type_chars("\033[C"); return;
    case KEY_LEFT:  type_chars("\033[D"); return;
    }
    char c = to_char(kbd, key);

    if (c)
        console_input(c);
}

static void all_up(struct kbd_t *kbd)
{
    for (unsigned k = 0; k < KEY_COUNT; k++)
        if (is_down(kbd, k))
            key(kbd, k, 0);
}

/* One byte of set 1. */
static void byte(struct kbd_t *kbd, uint8_t b)
{
    if (kbd->skip) {
        kbd->skip--;
        return;
    }
    switch (b) {
    case SC_EXTENDED:
        kbd->extended = 1;
        return;
    case SC_PAUSE:
        kbd->skip = 5;
        return;
    case REPLY_ACK:
        if (kbd->pending_leds >= 0) {
            kbd_send(kbd->ctl, (uint8_t)kbd->pending_leds);
            kbd->pending_leds = -1;
        }
        kbd->extended = 0;
        return;
    case REPLY_BAT_OK:          /* a keyboard was plugged in, or reset */
        all_up(kbd);
        kbd->extended = 0;
        return;
    case REPLY_RESEND:
    case REPLY_OVERRUN:
    case 0x00:
        kbd->extended = 0;
        return;
    }

    unsigned ext = kbd->extended;
    uint8_t sc = b & ~SC_RELEASE;
    unsigned k = ext ? extended_key(sc) : sc;

    kbd->extended = 0;
    if (k)
        key(kbd, k, !(b & SC_RELEASE));
}

/* Reset: an ACK and a passed self test, in either order. */
static void kbd_reset(struct kbd_t *kbd)
{
    int r1, r2;

    kbd_send(kbd->ctl, KBD_CMD_RESET);
    r1 = kbd_getc(kbd->ctl, 1000);
    r2 = r1 >= 0 ? kbd_getc(kbd->ctl, 1000) : r1;
    if (r1 == REPLY_BAT_FAIL || r2 == REPLY_BAT_FAIL)
        kprintf("i8042: keyboard failed its self test\n");
    else if (r1 < 0)
        kprintf("i8042: no keyboard answered (plug one in any time)\n");
    else if ((r1 == REPLY_ACK && r2 == REPLY_BAT_OK) ||
             (r1 == REPLY_BAT_OK && r2 == REPLY_ACK))
        kprintf("i8042: keyboard ready\n");
    else
        kprintf("i8042: odd reset reply %x %x\n", r1, r2 < 0 ? 0 : r2);

    /* Some keyboards follow with their ID; nothing here wants it. */
    while (kbd_getc(kbd->ctl, 50) >= 0)
        ;
}

static void i8042_task(void *arg)
{
    static struct kbd_t kbd;    /* one controller, one keyboard */

    kbd = (struct kbd_t){ .ctl = arg, .pending_leds = -1 };
    kbd_reset(&kbd);
    for (;;) {
        int b = kbd_getc(kbd.ctl, WAIT_FOREVER);

        if (b >= 0)
            byte(&kbd, (uint8_t)b);
    }
}

static int controller_init(struct i8042_t *ctl, uint8_t *config)
{
    int r;

    if (rd(ctl, STATUS) == 0xff)
        return E_NODEV;
    if (send_cmd(ctl, CMD_DISABLE_PORT1) != E_OK ||
        send_cmd(ctl, CMD_DISABLE_PORT2) != E_OK)
        return E_TIMEOUT;
    while (rd(ctl, STATUS) & STATUS_OUT_FULL)
        rd(ctl, DATA);

    if ((r = cmd_read(ctl, CMD_READ_CONFIG)) < 0)
        return r;
    *config = ((uint8_t)r & ~(CONFIG_PORT1_IRQ | CONFIG_PORT2_IRQ)) | CONFIG_TRANSLATE;
    if ((r = cmd_write(ctl, CMD_WRITE_CONFIG, *config)) != E_OK)
        return r;

    if ((r = cmd_read(ctl, CMD_SELF_TEST)) != REPLY_SELF_TEST_OK) {
        kprintf("i8042: self test failed (%x)\n", r);
        return r < 0 ? r : E_IO;
    }
    /* Some controllers reset their config in the self test. */
    if ((r = cmd_write(ctl, CMD_WRITE_CONFIG, *config)) != E_OK)
        return r;

    if ((r = cmd_read(ctl, CMD_TEST_PORT1)) != REPLY_PORT_TEST_OK) {
        kprintf("i8042: port 1 test failed (%x)\n", r);
        return r < 0 ? r : E_IO;
    }
    return send_cmd(ctl, CMD_ENABLE_PORT1);
}

static int probe(uint32_t node, void *ctx)
{
    struct i8042_t *ctl = &controller;
    char path[96];
    uint64_t size;
    uint8_t config = 0;
    int err;

    if (found)
        return 1;
    *ctl = (struct i8042_t){ .node = node };
    dev_path(node, path, sizeof path);
    if (dev_reg(node, 0, &ctl->base, &size) != E_OK ||
        dev_ino(node, &ctl->ino) != E_OK) {
        kprintf("i8042: %s: can't find its registers or interrupt\n", path);
        return 0;
    }
    err = controller_init(ctl, &config);
    if (err != E_OK) {
        kprintf("i8042: %s: controller init failed (%d)\n", path, err);
        return 0;
    }
    err = irq_register(ctl->ino, i8042_interrupt, ctl);
    if (err != E_OK) {
        kprintf("i8042: %s: INO %x is taken (%d)\n", path, ctl->ino, err);
        return 0;
    }
    config |= CONFIG_PORT1_IRQ;
    if (cmd_write(ctl, CMD_WRITE_CONFIG, config) != E_OK) {
        irq_unregister(ctl->ino);
        kprintf("i8042: %s: can't turn on its interrupt\n", path);
        return 0;
    }
    /* A byte that arrived while the interrupt was off raises nothing. */
    uint64_t flags = irq_save();
    i8042_interrupt(ctl);
    irq_restore(flags);

    found = ctl;
    kprintf("i8042: %s at %lx, INO %x\n", path, ctl->base, ctl->ino);
    task_create("i8042", i8042_task, ctl, TASK_PRIORITY_SYSTEM);

    /* OBP's input may be the kb_ps2 child; reading it would steal bytes. */
    console_note_input_node(node);
    for (uint32_t child = prom_child(node); child; child = prom_peer(child))
        console_note_input_node(child);
    return 1;
}

static int i8042_init(void)
{
    dev_for_each("8042", probe, nullptr);
    return found ? E_OK : E_NODEV;
}

DRIVER(i8042, i8042_init);
