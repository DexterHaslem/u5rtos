/*
 * A byte ring for one producer and one consumer, typically an interrupt
 * handler filling it and a task draining it. size must be a power of two.
 * head and tail only ever grow; their difference is the fill level. The
 * handler runs with interrupts off and the task never runs during it, so
 * on this single CPU no other locking is needed.
 */
#ifndef RING_H
#define RING_H

#include <stddef.h>
#include <stdint.h>

#define RING_SIZE 256

struct ring_t {
    volatile uint32_t head;     /* written by the producer */
    volatile uint32_t tail;     /* written by the consumer */
    uint8_t data[RING_SIZE];
};

static inline size_t ring_count(const struct ring_t *r)
{
    return r->head - r->tail;
}

/* Returns 0 (and drops the byte) when full. */
static inline int ring_put(struct ring_t *r, uint8_t byte)
{
    if (ring_count(r) == RING_SIZE)
        return 0;
    r->data[r->head % RING_SIZE] = byte;
    __asm__ volatile("" : : : "memory");
    r->head++;
    return 1;
}

/* Returns 0 when empty. */
static inline int ring_get(struct ring_t *r, uint8_t *byte)
{
    if (ring_count(r) == 0)
        return 0;
    *byte = r->data[r->tail % RING_SIZE];
    __asm__ volatile("" : : : "memory");
    r->tail++;
    return 1;
}

#endif
