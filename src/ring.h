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

static inline int ring_put(struct ring_t *r, uint8_t byte)
{
    if (ring_count(r) == RING_SIZE)
        return 0;
    r->data[r->head % RING_SIZE] = byte;
    __asm__ volatile("" : : : "memory");
    r->head++;
    return 1;
}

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
