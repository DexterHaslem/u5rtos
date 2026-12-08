#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

#define TIMER_HZ 100

/* Starts the %tick_cmpr interrupt at TIMER_HZ. */
void timer_init(void);

/* Stops it, before handing the machine back to OBP. */
void timer_stop(void);

/* From the level 14 soft interrupt. */
void timer_interrupt(void);

uint64_t timer_ticks(void);
uint64_t timer_uptime_ms(void);

static inline uint64_t timer_ms_to_ticks(uint64_t ms)
{
    return (ms * TIMER_HZ + 999) / 1000;
}

#endif
