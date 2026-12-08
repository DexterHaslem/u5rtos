#ifndef SYNC_H
#define SYNC_H

#include <stdint.h>

#include "sched.h"

/*
 * A zeroed mutex is unlocked. It belongs to the task that locked it: only
 * that task may unlock it, locking it twice is a panic, and interrupt
 * handlers cannot use it. While a system task waits for a mutex, a normal
 * task that holds it runs at system priority.
 */
struct mutex_t {
    struct task_t *owner;
    struct wait_queue_t waiters;
};

void mutex_lock(struct mutex_t *mutex);
void mutex_unlock(struct mutex_t *mutex);

/* Returns nonzero if it got the mutex. */
int mutex_try_lock(struct mutex_t *mutex);

/*
 * A zeroed semaphore is empty and has no limit. With a limit the count
 * stops there, so a limit of 1 makes a binary semaphore.
 */
struct semaphore_t {
    uint64_t count;
    uint64_t limit;
    struct wait_queue_t waiters;
};

void semaphore_init(struct semaphore_t *sem, uint64_t count, uint64_t limit);

/*
 * Returns E_OK, or E_TIMEOUT if no signal came within timeout_ms. The
 * timeout can be WAIT_FOREVER, or 0 to never block.
 */
int semaphore_wait(struct semaphore_t *sem, uint64_t timeout_ms);

/* Safe in interrupt handlers. */
void semaphore_signal(struct semaphore_t *sem);

#endif
