/*
 * Drivers register themselves with DRIVER(); kmain calls every init
 * function once the scheduler and interrupts are up. su.c is the example
 * to copy. A driver:
 *
 *   - finds its nodes in the OBP device tree (dev_for_each in dev.h),
 *   - gets its registers' physical address (dev_reg) and reaches them with
 *     phys_read8/phys_write8 and friends (cpu.h); nothing is mapped,
 *   - gets its INO (dev_ino) and hooks it with irq_register (irq.h),
 *   - keeps its interrupt handler short: take the data off the device into
 *     a ring (ring.h) and signal a semaphore,
 *   - and does the rest in a task of its own, which blocks on that
 *     semaphore and hands results up (console.h, input.h).
 *
 * init returns E_OK, or an error that kmain prints (E_NODEV: no hardware).
 */
#ifndef DRIVER_H
#define DRIVER_H

struct driver_t {
    const char *name;
    int (*init)(void);
};

#define DRIVER(ident, init_fn)                                        \
    static const struct driver_t driver_##ident                       \
        __attribute__((used, section(".drivers"), aligned(8))) =     \
        { #ident, init_fn }

void drivers_init(void);

#endif
