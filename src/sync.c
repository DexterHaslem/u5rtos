#include "sync.h"

#include "irq.h"
#include "errno.h"
#include "kprintf.h"
#include "task.h"

/* A handler would be acting as whichever task it happened to interrupt. */
static struct task_t *caller(void)
{
    if (irq_in_handler())
        panic("mutex: used in an interrupt handler");
    return task_current();
}

void mutex_lock(struct mutex_t *mutex)
{
    uint64_t flags = sched_lock();
    struct task_t *self = caller();

    if (mutex->owner == self)
        panic("mutex: %s locked it twice", self->name);

    if (!mutex->owner) {
        mutex->owner = self;
    } else {
        if (mutex->owner->priority < self->priority)
            sched_set_priority(mutex->owner, self->priority);
        sched_wait(&mutex->waiters, WAIT_FOREVER);
    }
    self->mutexes_held++;
    sched_unlock(flags);
}

int mutex_try_lock(struct mutex_t *mutex)
{
    uint64_t flags = sched_lock();
    struct task_t *self = caller();
    int locked = !mutex->owner;

    if (locked) {
        mutex->owner = self;
        self->mutexes_held++;
    }
    sched_unlock(flags);
    return locked;
}

/* The longest waiting of the most important waiters becomes the owner. */
void mutex_unlock(struct mutex_t *mutex)
{
    uint64_t flags = sched_lock();
    struct task_t *self = caller();

    if (mutex->owner != self)
        panic("mutex: %s unlocked one it does not hold", self->name);

    mutex->owner = sched_wake_one(&mutex->waiters);
    if (--self->mutexes_held == 0)
        sched_set_priority(self, self->base_priority);
    sched_unlock(flags);
}

void semaphore_init(struct semaphore_t *sem, uint64_t count, uint64_t limit)
{
    *sem = (struct semaphore_t){ .count = count, .limit = limit };
}

int semaphore_wait(struct semaphore_t *sem, uint64_t timeout_ms)
{
    uint64_t flags = sched_lock();
    int err = E_OK;

    if (sem->count)
        sem->count--;
    else
        err = sched_wait(&sem->waiters, sched_deadline(timeout_ms));
    sched_unlock(flags);
    return err;
}

/* A waiting task takes the signal directly, so the count stays at zero. */
void semaphore_signal(struct semaphore_t *sem)
{
    uint64_t flags = sched_lock();

    if (!sched_wake_one(&sem->waiters) &&
        (!sem->limit || sem->count < sem->limit))
        sem->count++;
    sched_unlock(flags);
}
