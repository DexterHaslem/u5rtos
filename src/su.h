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

void su_set_baud(struct su_t *su, unsigned baud);

void su_putc(struct su_t *su, uint8_t byte);

int su_getc(struct su_t *su, uint64_t timeout_ms);

struct su_t *su_list(void);
const char *su_role_name(unsigned role);

#endif
