#ifndef QUEUE_H
#define QUEUE_H

#include <stddef.h>
#include <stdint.h>

#include "sched.h"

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

int queue_send(struct queue_t *queue, const void *item, uint64_t timeout_ms);
int queue_receive(struct queue_t *queue, void *item, uint64_t timeout_ms);

#endif
