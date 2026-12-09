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
 *
 * Locking. There is one CPU, so the only lock is interrupts off:
 *
 *   uint64_t flags = irq_save();   ... touch shared state ...   irq_restore(flags);
 *
 *   - State shared between a handler and a task is touched by the task
 *     only inside irq_save/irq_restore. Handlers already run with
 *     interrupts off and need nothing.
 *   - Keep the section short: no OBP calls (kprintf is one), no sleeping,
 *     no semaphore_wait, no POLL_UNTIL. udelay and POLL_UNTIL_SPIN are
 *     fine for a few microseconds.
 *   - A function that expects its caller to hold the lock says so and
 *     starts with assert_irqs_off() (cpu.h).
 *
 * Waiting on hardware (timer.h): udelay(us) for settle times,
 * POLL_UNTIL(cond, ms) in a task, semaphore_wait(sem, ms) for interrupts.
 *
 * PCI drivers find their function with pci_find / pci_find_class (pci.h),
 * call pci_enable, and use dma_alloc / dma_addr (iommu.h) for buffers the
 * device reads or writes.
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
