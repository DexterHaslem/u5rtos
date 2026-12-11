#ifndef SCHED_H
#define SCHED_H

#include <stdint.h>

#include "list.h"

#define WAIT_FOREVER UINT64_MAX

struct task_t;

struct wait_queue_t {
    struct list_t tasks;
};

void sched_init(void);

void sched_tick(void);
void sched_preempt(void);

uint64_t sched_lock(void);
void sched_unlock(uint64_t flags);

uint64_t sched_deadline(uint64_t timeout_ms);

int sched_wait(struct wait_queue_t *queue, uint64_t deadline);
struct task_t *sched_wake_one(struct wait_queue_t *queue);
void sched_set_priority(struct task_t *task, unsigned priority);

#endif
