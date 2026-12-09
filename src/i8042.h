
/* qemu's sun4u put's a an 8042 controller on the EBus (openBIOS 8042->kb_ps2) */
/* TODO: port2 (mouse) stays off atm */
#ifndef I8042_H
#define I8042_H

#include <stdint.h>

#include "ring.h"
#include "sync.h"

struct i8042_t {
    uint32_t node;
    uint64_t base;              /* physical address of the data register */
    unsigned ino;
    struct ring_t rx;
    struct semaphore_t rx_ready;        /* one count per byte in rx */
    struct mutex_t lock;                /* writers, once the task runs */
    uint64_t rx_bytes;
    uint64_t rx_dropped;                /* ring full */
    uint64_t rx_errors;                 /* parity or timeout */
};

/* The controller, or NULL if there is none. */
struct i8042_t *i8042_get(void);

/* unit testing byte stuffing */
int i8042_inject(uint8_t byte);

#endif
