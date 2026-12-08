/*
 * Device interrupts on the Ultra 5 all come through the IIi's built-in PCI
 * host bridge (Sabre). Each source has an interrupt number (INO, 0-0x3f):
 * 0x00-0x1f are the PCI slots (bus A/B, slot, INTA-D), 0x20 and up the
 * onboard devices. Sabre's IMAP register for an INO routes it to the CPU as
 * an interrupt vector trap carrying the INO; its ICLR register re-arms it.
 * A driver gets its INO from its OBP node's "interrupts" property.
 */
#ifndef IRQ_H
#define IRQ_H

#define IRQ_INO_COUNT 64

/*
 * The handler runs with interrupts off, on the stack of whatever task was
 * interrupted, and may wake tasks (semaphore_signal, queue_send with a
 * timeout of 0) but never block. Registering enables the source.
 */
int irq_register(unsigned ino, void (*handler)(void *ctx), void *ctx);
void irq_unregister(unsigned ino);

/* True while an interrupt handler (or the tick) is running. */
int irq_in_handler(void);

/*
 * For obp.c, with interrupts off: keep device interrupts away from the CPU
 * while OBP's trap table is in place. Nests.
 */
void irq_hold(void);
void irq_release(void);

/* For prom_exit: turn off every registered source. */
void irq_shutdown(void);

/* From trap_dispatch. */
void irq_vector(void);
void irq_softint(unsigned level);

#endif
