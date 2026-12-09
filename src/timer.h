#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

#include "cpu.h"
#include "errno.h"

#define TIMER_HZ 100

/* Starts the %tick_cmpr interrupt at TIMER_HZ. */
void timer_init(void);

/* Stops it, before handing the machine back to OBP. */
void timer_stop(void);

/* From the level 14 soft interrupt. */
void timer_interrupt(void);

uint64_t timer_ticks(void);
uint64_t timer_uptime_ms(void);

/*
 * Busy-waits us microseconds on %tick, for hardware settle times (an IDE
 * register, a reset pulse). Works with interrupts off; needs timer_init
 * to have read the clock rate.
 * Keep it short (under a millisecond); for longer, task_sleep_ms.
 */
void udelay(uint64_t us);

/* %tick counts per microsecond (the CPU clock in MHz). */
uint64_t timer_tick_rate_us(void);

/*
 * Evaluates cond until it is true or timeout_ms have passed, sleeping a
 * scheduler tick between tries; E_OK or E_TIMEOUT. For "wait for BSY to
 * clear" style loops in a task (it sleeps, so not in a handler, and not
 * with interrupts off). Needs task.h where it is used.
 */
#define POLL_UNTIL(cond, timeout_ms) ({                                  \
    uint64_t poll_end_ = timer_ticks() + timer_ms_to_ticks(timeout_ms);  \
    int poll_err_ = E_TIMEOUT;                                           \
    for (;;) {                                                           \
        if (cond) { poll_err_ = E_OK; break; }                           \
        if (timer_ticks() >= poll_end_) {                                \
            if (cond) poll_err_ = E_OK;                                  \
            break;                                                       \
        }                                                                \
        task_sleep_ms(1000 / TIMER_HZ);                                  \
    }                                                                    \
    poll_err_; })

/*
 * The same, spinning on %tick instead of sleeping, for the few places
 * that cannot sleep (interrupts off, early init). Short timeouts only.
 */
#define POLL_UNTIL_SPIN(cond, timeout_us) ({                             \
    uint64_t spin_end_ = cpu_tick() + (timeout_us) * timer_tick_rate_us(); \
    int spin_err_ = E_TIMEOUT;                                           \
    for (;;) {                                                           \
        if (cond) { spin_err_ = E_OK; break; }                           \
        if (cpu_tick() >= spin_end_) {                                   \
            if (cond) spin_err_ = E_OK;                                  \
            break;                                                       \
        }                                                                \
        cpu_relax();                                                     \
    }                                                                    \
    spin_err_; })

static inline uint64_t timer_ms_to_ticks(uint64_t ms)
{
    return (ms * TIMER_HZ + 999) / 1000;
}

#endif
