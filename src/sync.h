#ifndef SYNC_H
#define SYNC_H

#include <stdint.h>

#include "sched.h"

struct mutex_t {
    struct task_t *owner;
    struct wait_queue_t waiters;
};

void mutex_lock(struct mutex_t *mutex);
void mutex_unlock(struct mutex_t *mutex);

int mutex_try_lock(struct mutex_t *mutex);

struct semaphore_t {
    uint64_t count;
    uint64_t limit;
    struct wait_queue_t waiters;
};

void semaphore_init(struct semaphore_t *sem, uint64_t count, uint64_t limit);

int semaphore_wait(struct semaphore_t *sem, uint64_t timeout_ms);

void semaphore_signal(struct semaphore_t *sem);

#endif
