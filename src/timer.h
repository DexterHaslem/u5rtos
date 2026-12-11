#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

#include "cpu.h"
#include "errno.h"

#define TIMER_HZ 100

void timer_init(void);

void timer_stop(void);

void timer_interrupt(void);

uint64_t timer_ticks(void);
uint64_t timer_uptime_ms(void);

void udelay(uint64_t us);

uint64_t timer_tick_rate_us(void);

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
