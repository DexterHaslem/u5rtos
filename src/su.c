#include "su.h"

#include "console.h"
#include "cpu.h"
#include "dev.h"
#include "driver.h"
#include "errno.h"
#include "irq.h"
#include "kmalloc.h"
#include "kprintf.h"
#include "lib.h"
#include "obp.h"
#include "sunkbd.h"
#include "sunmouse.h"
#include "task.h"
#include "timer.h"

/* 16550 registers, one byte apart. */
#define RBR 0   /* receive buffer (read) */
#define THR 0   /* transmit holding (write) */
#define DLL 0   /* divisor latch, with LCR_DLAB */
#define IER 1
#define DLM 1
#define IIR 2   /* interrupt identification (read) */
#define FCR 2   /* FIFO control (write) */
#define LCR 3
#define MCR 4
#define LSR 5
#define MSR 6

#define IER_RDI  0x01   /* received data available */
#define IER_RLSI 0x04   /* receiver line status */

#define IIR_NO_INT 0x01
#define IIR_ID     0x0e
#define IIR_MSI    0x00
#define IIR_THRI   0x02
#define IIR_RDI    0x04
#define IIR_RLSI   0x06
#define IIR_TIMEOUT 0x0c

#define FCR_ENABLE   0x01
#define FCR_CLEAR_RX 0x02
#define FCR_CLEAR_TX 0x04

#define LCR_8N1  0x03
#define LCR_DLAB 0x80

#define MCR_DTR  0x01
#define MCR_RTS  0x02
#define MCR_OUT2 0x08   /* gates the interrupt line on PC-style UARTs */

#define LSR_DR   0x01
#define LSR_ERRS 0x1e   /* overrun, parity, framing, break */
#define LSR_THRE 0x20

/* The SuperIO's UART clock is 1.8432 MHz: divisor = 115200 / baud. */
#define SU_BAUD_BASE 115200

static struct su_t *ports;

static uint8_t rd(struct su_t *su, unsigned reg)
{
    return phys_read8(su->base + reg);
}

static void wr(struct su_t *su, unsigned reg, uint8_t v)
{
    phys_write8(su->base + reg, v);
}

void su_set_baud(struct su_t *su, unsigned baud)
{
    unsigned div = SU_BAUD_BASE / baud;
    uint64_t flags = irq_save();

    wr(su, LCR, LCR_DLAB);
    wr(su, DLL, div & 0xff);
    wr(su, DLM, div >> 8);
    wr(su, LCR, LCR_8N1);
    irq_restore(flags);
}

void su_putc(struct su_t *su, uint8_t byte)
{
    while (!(rd(su, LSR) & LSR_THRE))
        task_yield();
    wr(su, THR, byte);
}

int su_getc(struct su_t *su, uint64_t timeout_ms)
{
    uint8_t byte = 0;
    int err = semaphore_wait(&su->rx_ready, timeout_ms);

    if (err != E_OK)
        return err;
    ring_get(&su->rx, &byte);
    return byte;
}

struct su_t *su_list(void)
{
    return ports;
}

const char *su_role_name(unsigned role)
{
    static const char *const names[] = { "tty", "keyboard", "mouse" };

    return role < ARRAY_SIZE(names) ? names[role] : "?";
}

/*
 * Runs with interrupts off. Empties the receiver, so the UART drops its
 * interrupt line before irq.c re-arms the INO.
 */
static void su_interrupt(void *ctx)
{
    struct su_t *su = ctx;
    uint8_t iir;

    while (!((iir = rd(su, IIR)) & IIR_NO_INT)) {
        switch (iir & IIR_ID) {
        case IIR_RLSI:
        case IIR_RDI:
        case IIR_TIMEOUT:
            for (uint8_t lsr; (lsr = rd(su, LSR)) & (LSR_DR | LSR_ERRS);) {
                if (lsr & LSR_ERRS)
                    su->rx_errors++;
                if (!(lsr & LSR_DR))
                    continue;
                uint8_t byte = rd(su, RBR);

                su->rx_bytes++;
                if (ring_put(&su->rx, byte))
                    semaphore_signal(&su->rx_ready);
                else
                    su->rx_dropped++;
            }
            break;
        case IIR_MSI:
            rd(su, MSR);
            break;
        default:        /* THRI: never enabled */
            break;
        }
    }
}

/* "su=keyboard" (or mouse, tty) in the boot arguments overrides OBP. */
static int role_override(void)
{
    char args[128] = { 0 };
    const char *p;
    uint32_t chosen = prom_finddevice("/chosen");

    prom_getprop(chosen, "bootargs", args, sizeof args - 1);
    for (p = args; *p; p++) {
        if (strncmp(p, "su=", 3) != 0)
            continue;
        p += 3;
        if (strncmp(p, "keyboard", 8) == 0)
            return SU_ROLE_KEYBOARD;
        if (strncmp(p, "mouse", 5) == 0)
            return SU_ROLE_MOUSE;
        if (strncmp(p, "tty", 3) == 0)
            return SU_ROLE_TTY;
    }
    return -1;
}

static int probe(uint32_t node, void *ctx)
{
    int override = *(int *)ctx;
    char path[96];
    uint64_t size;
    struct su_t *su = kzalloc(sizeof *su);
    int err;

    if (!su)
        return 1;
    su->node = node;
    dev_path(node, path, sizeof path);
    if (dev_reg(node, 0, &su->base, &size) != E_OK ||
        dev_ino(node, &su->ino) != E_OK) {
        kprintf("su: %s: can't find its registers or interrupt\n", path);
        kfree(su);
        return 0;
    }
    if (override >= 0)
        su->role = (unsigned)override;
    else if (dev_has_prop(node, "keyboard"))
        su->role = SU_ROLE_KEYBOARD;
    else if (dev_has_prop(node, "mouse"))
        su->role = SU_ROLE_MOUSE;
    else
        su->role = SU_ROLE_TTY;

    /* Quiet, FIFOs on and empty, then any stale state read away. */
    wr(su, IER, 0);
    wr(su, FCR, FCR_ENABLE | FCR_CLEAR_RX | FCR_CLEAR_TX);
    wr(su, MCR, MCR_DTR | MCR_RTS | MCR_OUT2);
    if (su->role != SU_ROLE_TTY)        /* a tty keeps OBP's speed */
        su_set_baud(su, 1200);
    while (rd(su, LSR) & LSR_DR)
        rd(su, RBR);
    rd(su, IIR);
    rd(su, MSR);

    err = irq_register(su->ino, su_interrupt, su);
    if (err != E_OK) {
        kprintf("su: %s: INO %x is taken (%d)\n", path, su->ino, err);
        kfree(su);
        return 0;
    }
    wr(su, IER, IER_RDI | IER_RLSI);
    su->next = ports;
    ports = su;
    kprintf("su: %s at %lx, INO %x, %s\n", path, su->base, su->ino,
            su_role_name(su->role));

    switch (su->role) {
    case SU_ROLE_KEYBOARD:
        sunkbd_attach(su);
        break;
    case SU_ROLE_MOUSE:
        sunmouse_attach(su);
        break;
    default:
        console_attach_tty(su);
        break;
    }
    console_note_input_node(node);
    return 0;
}

static int su_init(void)
{
    int override = role_override();

    dev_for_each("su", probe, &override);
    dev_for_each("su_pnp", probe, &override);
    return ports ? E_OK : E_NODEV;
}

DRIVER(su, su_init);
