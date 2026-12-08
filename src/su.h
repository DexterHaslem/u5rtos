/*
 * The "su" UARTs: the two 16550-compatible serial ports in the Ultra 5's
 * NS PC87332 SuperIO, on the EBus. On the real machine one is wired to the
 * keyboard connector and one to the mouse (OBP marks the nodes with
 * "keyboard" and "mouse" properties); QEMU has one, its serial console.
 *
 * su.c is the hardware part: it finds the nodes, programs the UART, and
 * moves received bytes from the interrupt handler into a ring that a task
 * reads with su_getc. What the bytes mean is up to the protocol that the
 * port is attached to: sunkbd.c, sunmouse.c, or the console (a plain tty).
 */
#ifndef SU_H
#define SU_H

#include <stdint.h>

#include "ring.h"
#include "sync.h"

enum {
    SU_ROLE_TTY,
    SU_ROLE_KEYBOARD,
    SU_ROLE_MOUSE
};

struct su_t {
    uint32_t node;
    uint64_t base;              /* physical address of register 0 */
    unsigned ino;
    unsigned role;
    struct ring_t rx;
    struct semaphore_t rx_ready;        /* one count per byte in rx */
    uint64_t rx_bytes;
    uint64_t rx_dropped;                /* ring full */
    uint64_t rx_errors;                 /* overrun, parity, framing */
    struct su_t *next;
};

/* 8 data bits, no parity, 1 stop bit. */
void su_set_baud(struct su_t *su, unsigned baud);

/* Waits for the transmitter, so not from an interrupt handler. */
void su_putc(struct su_t *su, uint8_t byte);

/* The next received byte, or E_TIMEOUT. One task per port reads it. */
int su_getc(struct su_t *su, uint64_t timeout_ms);

/* The ports that were found, for the shell's "devs". */
struct su_t *su_list(void);
const char *su_role_name(unsigned role);

#endif
