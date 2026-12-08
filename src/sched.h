#ifndef SCHED_H
#define SCHED_H

#include <stdint.h>

#include "list.h"

#define WAIT_FOREVER UINT64_MAX

struct task_t;

/* Blocked tasks, most important first. A zeroed queue is empty. */
struct wait_queue_t {
    struct list_t tasks;
};

/* The caller becomes the first task, at system priority. */
void sched_init(void);

/* Called from the timer interrupt and at the end of every interrupt. */
void sched_tick(void);
void sched_preempt(void);

/*
 * What follows is for building things that block, like the ones in
 * sync.h. One lock guards the scheduler, every wait queue and the
 * state of whatever is built on them:
 *
 *     flags = sched_lock();
 *     while (!condition)
 *         sched_wait(&queue, WAIT_FOREVER);
 *     sched_unlock(flags);
 *
 * and to wake it, from a task or an interrupt handler:
 *
 *     flags = sched_lock();
 *     condition = 1;
 *     sched_wake_one(&queue);
 *     sched_unlock(flags);
 *
 * A woken task that outranks the caller runs as soon as the caller unlocks,
 * or at the end of the interrupt when the caller is a handler.
 */
uint64_t sched_lock(void);
void sched_unlock(uint64_t flags);

/*
 * Turns a timeout into the deadline sched_wait takes: a tick count, or
 * WAIT_FOREVER. A timeout of 0 gives a deadline that never blocks.
 */
uint64_t sched_deadline(uint64_t timeout_ms);

/*
 * Called with the lock held. sched_wait blocks the current task until it is
 * woken (E_OK) or the deadline passes (E_TIMEOUT); queue may be NULL to just
 * sleep. sched_wake_one returns the task it woke, or NULL.
 */
int sched_wait(struct wait_queue_t *queue, uint64_t deadline);
struct task_t *sched_wake_one(struct wait_queue_t *queue);
void sched_set_priority(struct task_t *task, unsigned priority);

#endif
