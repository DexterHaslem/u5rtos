#include "work.h"

#include "cpu.h"
#include "kprintf.h"
#include "sched.h"
#include "task.h"
#include "timer.h"

enum {
    WORK_IDLE,
    WORK_PENDING,
    WORK_DELAYED
};

static struct list_t pending;
static struct list_t delayed;      /* by due tick */
static struct wait_queue_t waiter;

static struct work_t *work_of(struct list_node_t *node)
{
    return node ? list_entry(node, struct work_t, node) : nullptr;
}

static void kick(void)
{
    sched_wake_one(&waiter);
}

static void work_task(void *arg)
{
    for (;;) {
        uint64_t flags = sched_lock();
        uint64_t now = timer_ticks();
        struct work_t *w;

        while ((w = work_of(delayed.first)) && w->due <= now) {
            list_remove(&delayed, &w->node);
            w->state = WORK_PENDING;
            list_push_back(&pending, &w->node);
        }
        w = work_of(pending.first);
        if (!w) {
            struct work_t *next = work_of(delayed.first);

            sched_wait(&waiter, next ? next->due : WAIT_FOREVER);
            sched_unlock(flags);
            continue;
        }
        list_remove(&pending, &w->node);
        w->state = WORK_IDLE;
        sched_unlock(flags);
        w->fn(w);
    }
}

void work_init_system(void)
{
    if (!task_create("work", work_task, nullptr, TASK_PRIORITY_SYSTEM))
        panic("work: cannot create its task");
}

void work_init(struct work_t *work, void (*fn)(struct work_t *work))
{
    *work = (struct work_t){ .fn = fn };
}

int work_queue(struct work_t *work)
{
    uint64_t flags = sched_lock();
    int queued = work->state == WORK_IDLE;

    if (queued) {
        work->state = WORK_PENDING;
        list_push_back(&pending, &work->node);
        kick();
    }
    sched_unlock(flags);
    return queued;
}

int work_queue_delayed(struct work_t *work, uint64_t ms)
{
    uint64_t flags;
    struct list_node_t *pos;
    int queued;

    if (ms == 0)
        return work_queue(work);
    flags = sched_lock();
    queued = work->state == WORK_IDLE;
    if (queued) {
        work->state = WORK_DELAYED;
        work->due = sched_deadline(ms);
        for (pos = delayed.first; pos && work_of(pos)->due <= work->due; pos = pos->next)
            ;
        list_insert_before(&delayed, pos, &work->node);
        if (delayed.first == &work->node)
            kick();
    }
    sched_unlock(flags);
    return queued;
}

int work_cancel(struct work_t *work)
{
    uint64_t flags = sched_lock();
    int was = work->state;

    if (was == WORK_PENDING)
        list_remove(&pending, &work->node);
    else if (was == WORK_DELAYED)
        list_remove(&delayed, &work->node);
    work->state = WORK_IDLE;
    sched_unlock(flags);
    return was != WORK_IDLE;
}
