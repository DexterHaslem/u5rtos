#ifndef QUEUE_H
#define QUEUE_H

#include <stddef.h>
#include <stdint.h>

#include "sched.h"

/*
 * A fixed-size FIFO for passing items between tasks, or from an interrupt
 * handler to a task. Items are copied in and out, and the caller provides
 * the storage: capacity * item_size bytes.
 */
struct queue_t {
    unsigned char *storage;
    size_t item_size;
    size_t capacity;
    size_t count;
    size_t head;
    struct wait_queue_t senders;
    struct wait_queue_t receivers;
};

void queue_init(struct queue_t *queue, void *storage, size_t item_size,
                size_t capacity);

/*
 * Both return E_OK, or E_TIMEOUT if the queue stayed full (send) or empty
 * (receive) for timeout_ms. The timeout can be WAIT_FOREVER, or 0 to never
 * block, which is the only kind an interrupt handler may use.
 */
int queue_send(struct queue_t *queue, const void *item, uint64_t timeout_ms);
int queue_receive(struct queue_t *queue, void *item, uint64_t timeout_ms);

#endif
