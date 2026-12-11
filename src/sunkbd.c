#include "sunkbd.h"

#include <stdint.h>

#include "console.h"
#include "errno.h"
#include "input.h"
#include "kprintf.h"
#include "obp.h"
#include "su.h"
#include "task.h"

/* bytes from the keyboard. anything else is a key: number | 0x80 if released. */
#define KBD_RESET_REPLY  0xff   /* then the keyboard type */
#define KBD_LAYOUT_REPLY 0xfe   /* then the layout number */
#define KBD_ERROR        0x7e
#define KBD_IDLE         0x7f   /* every key is up */
#define KBD_RELEASE      0x80

/* commands to the keyboard. */
#define KBD_CMD_RESET  0x01
#define KBD_CMD_LEDS   0x0e     /* then a mask of kbd_led_* */
#define KBD_CMD_LAYOUT 0x0f

#define KBD_LED_CAPS 0x08

/* key numbers that are not characters. */
#define KEY_STOP      0x01      /* l1 */
#define KEY_A         0x4d
#define KEY_ALT       0x13
#define KEY_UP        0x14
#define KEY_LEFT      0x18
#define KEY_DOWN      0x1b
#define KEY_RIGHT     0x1c
#define KEY_CTRL      0x4c
#define KEY_SHIFT_L   0x63
#define KEY_SHIFT_R   0x6e
#define KEY_CAPS_LOCK 0x77

/* us type 5 layout, by key number. */
static const char keymap_plain[128] = {
    [0x1d] = '\033',
    [0x1e] = '1',
    [0x1f] = '2',
    [0x20] = '3',
    [0x21] = '4',
    [0x22] = '5',
    [0x23] = '6',
    [0x24] = '7',
    [0x25] = '8',
    [0x26] = '9',
    [0x27] = '0',
    [0x28] = '-',
    [0x29] = '=',
    [0x2a] = '`',
    [0x2b] = '\b',
    [0x2e] = '/',
    [0x2f] = '*',
    [0x32] = '.',
    [0x35] = '\t',
    [0x36] = 'q',
    [0x37] = 'w',
    [0x38] = 'e',
    [0x39] = 'r',
    [0x3a] = 't',
    [0x3b] = 'y',
    [0x3c] = 'u',
    [0x3d] = 'i',
    [0x3e] = 'o',
    [0x3f] = 'p',
    [0x40] = '[',
    [0x41] = ']',
    [0x42] = '\177',
    [0x44] = '7',
    [0x45] = '8',
    [0x46] = '9',
    [0x47] = '-',
    [0x4d] = 'a',
    [0x4e] = 's',
    [0x4f] = 'd',
    [0x50] = 'f',
    [0x51] = 'g',
    [0x52] = 'h',
    [0x53] = 'j',
    [0x54] = 'k',
    [0x55] = 'l',
    [0x56] = ';',
    [0x57] = '\'',
    [0x58] = '\\',
    [0x59] = '\n',
    [0x5a] = '\n',
    [0x5b] = '4',
    [0x5c] = '5',
    [0x5d] = '6',
    [0x5e] = '0',
    [0x64] = 'z',
    [0x65] = 'x',
    [0x66] = 'c',
    [0x67] = 'v',
    [0x68] = 'b',
    [0x69] = 'n',
    [0x6a] = 'm',
    [0x6b] = ',',
    [0x6c] = '.',
    [0x6d] = '/',
    [0x70] = '1',
    [0x71] = '2',
    [0x72] = '3',
    [0x79] = ' ',
    [0x7d] = '+',
};

static const char keymap_shifted[128] = {
    [0x1d] = '\033',
    [0x1e] = '!',
    [0x1f] = '@',
    [0x20] = '#',
    [0x21] = '$',
    [0x22] = '%',
    [0x23] = '^',
    [0x24] = '&',
    [0x25] = '*',
    [0x26] = '(',
    [0x27] = ')',
    [0x28] = '_',
    [0x29] = '+',
    [0x2a] = '~',
    [0x2b] = '\b',
    [0x2e] = '/',
    [0x2f] = '*',
    [0x32] = '.',
    [0x35] = '\t',
    [0x36] = 'Q',
    [0x37] = 'W',
    [0x38] = 'E',
    [0x39] = 'R',
    [0x3a] = 'T',
    [0x3b] = 'Y',
    [0x3c] = 'U',
    [0x3d] = 'I',
    [0x3e] = 'O',
    [0x3f] = 'P',
    [0x40] = '{',
    [0x41] = '}',
    [0x42] = '\177',
    [0x44] = '7',
    [0x45] = '8',
    [0x46] = '9',
    [0x47] = '-',
    [0x4d] = 'A',
    [0x4e] = 'S',
    [0x4f] = 'D',
    [0x50] = 'F',
    [0x51] = 'G',
    [0x52] = 'H',
    [0x53] = 'J',
    [0x54] = 'K',
    [0x55] = 'L',
    [0x56] = ':',
    [0x57] = '"',
    [0x58] = '|',
    [0x59] = '\n',
    [0x5a] = '\n',
    [0x5b] = '4',
    [0x5c] = '5',
    [0x5d] = '6',
    [0x5e] = '0',
    [0x64] = 'Z',
    [0x65] = 'X',
    [0x66] = 'C',
    [0x67] = 'V',
    [0x68] = 'B',
    [0x69] = 'N',
    [0x6a] = 'M',
    [0x6b] = '<',
    [0x6c] = '>',
    [0x6d] = '?',
    [0x70] = '1',
    [0x71] = '2',
    [0x72] = '3',
    [0x79] = ' ',
    [0x7d] = '+',
};

enum { STATE_KEY, STATE_TYPE, STATE_LAYOUT };

struct sunkbd_t {
    struct su_t *su;
    unsigned state;
    uint8_t down[128 / 8];      /* which keys are held */
    unsigned shift, ctrl, alt, caps;
};

static void set_leds(struct sunkbd_t *kbd)
{
    su_putc(kbd->su, KBD_CMD_LEDS);
    su_putc(kbd->su, kbd->caps ? KBD_LED_CAPS : 0);
}

static void type_chars(const char *s)
{
    while (*s)
        console_input(*s++);
}

static char to_char(struct sunkbd_t *kbd, unsigned key)
{
    char c = kbd->shift ? keymap_shifted[key] : keymap_plain[key];

    if (kbd->caps && c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    else if (kbd->caps && c >= 'A' && c <= 'Z')
        c += 'a' - 'A';
    if (kbd->ctrl && ((c >= 'a' && c <= 'z') || (c >= '@' && c <= '_')))
        c &= 0x1f;
    return c;
}

static void key(struct sunkbd_t *kbd, unsigned key, int down)
{
    uint8_t bit = 1u << (key & 7);
    int was_down = !!(kbd->down[key / 8] & bit);

    if (!down && !was_down)
        return;
    kbd->down[key / 8] = down ? kbd->down[key / 8] | bit : kbd->down[key / 8] & ~bit;
    input_report(&(struct input_event_t){
        .type = INPUT_KEY, .code = (uint8_t)key, .down = (uint8_t)down });

    switch (key) {
    case KEY_SHIFT_L:
    case KEY_SHIFT_R:
        kbd->shift = (kbd->down[KEY_SHIFT_L / 8] & 1u << (KEY_SHIFT_L & 7)) ||
                     (kbd->down[KEY_SHIFT_R / 8] & 1u << (KEY_SHIFT_R & 7));
        return;
    case KEY_CTRL:
        kbd->ctrl = down;
        return;
    case KEY_ALT:
        kbd->alt = down;
        return;
    case KEY_CAPS_LOCK:
        if (down) {
            kbd->caps = !kbd->caps;
            set_leds(kbd);
        }
        return;
    }
    if (!down)
        return;
    if (key == KEY_A && (kbd->down[KEY_STOP / 8] & 1u << (KEY_STOP & 7))) {
        kprintf_loud(1);
        kprintf("kbd: stop-a, back to obp\n");
        prom_exit();
    }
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

static void all_up(struct sunkbd_t *kbd)
{
    for (unsigned k = 0; k < 128; k++)
        if (kbd->down[k / 8] & 1u << (k & 7))
            key(kbd, k, 0);
}

static void byte(struct sunkbd_t *kbd, uint8_t b)
{
    switch (kbd->state) {
    case STATE_TYPE:
        kbd->state = STATE_KEY;
        kprintf("kbd: type %u keyboard\n", b);
        su_putc(kbd->su, KBD_CMD_LAYOUT);
        return;
    case STATE_LAYOUT:
        kbd->state = STATE_KEY;
        kprintf("kbd: layout %u (using US)\n", b);
        set_leds(kbd);
        return;
    }
    switch (b) {
    case KBD_RESET_REPLY:       /* also sent when one is plugged in */
        all_up(kbd);
        kbd->state = STATE_TYPE;
        break;
    case KBD_LAYOUT_REPLY:
        kbd->state = STATE_LAYOUT;
        break;
    case KBD_ERROR:
        kprintf("kbd: keyboard reports an error\n");
        break;
    case KBD_IDLE:
        all_up(kbd);
        break;
    default:
        key(kbd, b & ~KBD_RELEASE, !(b & KBD_RELEASE));
        break;
    }
}

static void sunkbd_task(void *arg)
{
    struct sunkbd_t *kbd = arg;
    int b;

    su_putc(kbd->su, KBD_CMD_RESET);
    b = su_getc(kbd->su, 1000);
    if (b < 0)
        kprintf("kbd: no keyboard answered (plug one in any time)\n");
    for (; ; b = su_getc(kbd->su, WAIT_FOREVER))
        if (b >= 0)
            byte(kbd, (uint8_t)b);
}

void sunkbd_attach(struct su_t *su)
{
    static struct sunkbd_t kbd;         /* the machine has one keyboard */

    kbd.su = su;
    task_create("kbd", sunkbd_task, &kbd, TASK_PRIORITY_SYSTEM);
}
