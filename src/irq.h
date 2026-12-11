#ifndef IRQ_H
#define IRQ_H

#include <stdint.h>

#define IRQ_INO_COUNT 64

int irq_register(unsigned ino, void (*handler)(void *ctx), void *ctx);
void irq_unregister(unsigned ino, void (*handler)(void *ctx), void *ctx);

void irq_mask(unsigned ino);
void irq_unmask(unsigned ino);

int irq_in_handler(void);

void irq_hold(void);
void irq_release(void);

void irq_shutdown(void);

void irq_vector(void);
void irq_softint(unsigned level);

uint64_t irq_count(unsigned ino);
void irq_print(void);

#endif
