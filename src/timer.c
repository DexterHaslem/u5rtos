/*
 * The scheduler tick is the CPU's own %tick counter, which runs at the CPU
 * clock: when %tick reaches %tick_cmpr the CPU raises soft interrupt level
 * 14. Each interrupt sets the next compare value one period after the last
 * one, so the rate does not drift with interrupt latency.
 */
#include "timer.h"

#include "cpu.h"
#include "kprintf.h"
#include "obp.h"
#include "sched.h"

static volatile uint64_t ticks;
#define TICK_INT_DIS (1UL << 63)

static uint64_t period;
static uint64_t ticks_per_us;
static uint64_t next_compare;

/*
 * UltraSPARC-I/II erratum: a write to %tick_cmpr can be lost unless it is
 * followed by a read of it in the same I-cache line, hence the alignment.
 */
static void set_compare(uint64_t value)
{
    __asm__ volatile("ba,pt %%xcc, 1f\n\t"
                     " nop\n\t"
                     ".align 64\n"
                     "1:\twr %0, 0, %%tick_cmpr\n\t"
                     "rd %%tick_cmpr, %%g0"
                     : : "r"(value) : "memory");
}

void timer_init(void)
{
    uint64_t hz = prom_cpu_frequency();

    if (!hz)
        panic("timer: no clock-frequency on the cpu node");
    period = hz / TIMER_HZ;
    ticks_per_us = hz / 1000000 ? hz / 1000000 : 1;
    next_compare = cpu_tick() + period;
    set_compare(next_compare);
    kprintf("timer: cpu %lu MHz, tick %u Hz\n", hz / 1000000, TIMER_HZ);
}

/* For leaving to OBP: no more level 14 interrupts. */
void timer_stop(void)
{
    set_compare(TICK_INT_DIS);
    __asm__ volatile("wr %0, 0, %%clear_softint" : : "r"(1UL) : "memory");
}

void timer_interrupt(void)
{
    uint64_t now = cpu_tick();

    next_compare += period;
    if (next_compare <= now)            /* fell behind (OBP call, say) */
        next_compare = now + period;
    set_compare(next_compare);

    ticks++;
    sched_tick();
}

uint64_t timer_ticks(void)
{
    return ticks;
}

uint64_t timer_uptime_ms(void)
{
    return ticks * 1000 / TIMER_HZ;
}

uint64_t timer_tick_rate_us(void)
{
    return ticks_per_us;
}

void udelay(uint64_t us)
{
    uint64_t end = cpu_tick() + us * ticks_per_us;

    while (cpu_tick() < end)
        cpu_relax();
}
