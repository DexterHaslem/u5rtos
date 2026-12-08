#include "sched.h"

#include <stddef.h>

#include "cpu.h"
#include "errno.h"
#include "irq.h"
#include "kmalloc.h"
#include "kprintf.h"
#include "mmu.h"
#include "pmm.h"
#include "task.h"
#include "timer.h"

#define STACK_AREA (1UL << STACK_AREA_SHIFT)
#define STACK_TTE  (TTE_V | TTE_CP | TTE_P | TTE_W)

/*
 * One TTE per page of the stack area, read by the TLB miss handler; zero for
 * guard pages and free slots. No TTE_CV: the stack pages are also visible
 * through the direct map, at a virtual address that may index the D-cache
 * differently, so keeping them out of the D-cache avoids stale aliases.
 */
extern uint64_t stack_ttes[STACK_SLOTS * STACK_SLOT_PAGES];

void switch_to(struct context_t *prev, struct context_t *next);
void task_trampoline(void);

/*
 * No initialised data anywhere: OBP's "boot" after "exit" re-enters the
 * image as it was left, and only .bss gets cleared again.
 */
static struct task_t boot_task;
static struct task_t *current;
static struct list_t ready[TASK_PRIORITY_COUNT];
static struct list_t sleepers;
static struct list_t dead;
static int need_resched;
static unsigned next_id;

static struct task_t *task_of(struct list_node_t *node)
{
    return node ? list_entry(node, struct task_t, node) : NULL;
}

static struct task_t *sleeper_of(struct list_node_t *node)
{
    return node ? list_entry(node, struct task_t, sleep_node) : NULL;
}

static void make_ready(struct task_t *task)
{
    task->state = TASK_READY;
    list_push_back(&ready[task->priority], &task->node);
    if (task->priority > current->priority)
        need_resched = 1;
}

static void wait_queue_add(struct wait_queue_t *queue, struct task_t *task)
{
    struct list_node_t *pos = queue->tasks.first;

    while (pos && task_of(pos)->priority >= task->priority)
        pos = pos->next;
    list_insert_before(&queue->tasks, pos, &task->node);
    task->wait_queue = queue;
}

static void sleepers_add(struct task_t *task)
{
    struct list_node_t *pos = sleepers.first;

    while (pos && sleeper_of(pos)->wake_tick <= task->wake_tick)
        pos = pos->next;
    list_insert_before(&sleepers, pos, &task->sleep_node);
}

static void unblock(struct task_t *task)
{
    if (task->wait_queue) {
        list_remove(&task->wait_queue->tasks, &task->node);
        task->wait_queue = NULL;
    }
    if (task->wake_tick != WAIT_FOREVER)
        list_remove(&sleepers, &task->sleep_node);
    make_ready(task);
}

static uint64_t slot_base(unsigned slot)
{
    return STACK_AREA + (uint64_t)slot * STACK_SLOT_PAGES * PAGE_SIZE;
}

static uint64_t *slot_ttes(unsigned slot)
{
    return &stack_ttes[slot * STACK_SLOT_PAGES + STACK_GUARD_PAGES];
}

/* Returns a free slot mapped onto the pages at phys, or -1. */
static int stack_map(uint64_t phys)
{
    uint64_t flags = irq_save();

    for (unsigned slot = 0; slot < STACK_SLOTS; slot++) {
        uint64_t *ttes = slot_ttes(slot);

        if (ttes[0])
            continue;
        for (unsigned i = 0; i < TASK_STACK_PAGES; i++)
            ttes[i] = STACK_TTE | (phys + i * PAGE_SIZE);
        irq_restore(flags);
        return (int)slot;
    }
    irq_restore(flags);
    return -1;
}

/* Clear the TTEs first, then the TLB, so nothing can reload them. */
static void stack_unmap(unsigned slot)
{
    uint64_t flags = irq_save();
    uint64_t *ttes = slot_ttes(slot);

    for (unsigned i = 0; i < TASK_STACK_PAGES; i++) {
        uint64_t va = slot_base(slot) + (STACK_GUARD_PAGES + i) * PAGE_SIZE;

        ttes[i] = 0;
        ASI_WRITE(va | MMU_DEMAP_NUCLEUS, ASI_DMMU_DEMAP, 0);
    }
    irq_restore(flags);
}

/*
 * Called with interrupts off. They stay off across the switch and the task
 * that runs next turns them back on, from wherever it called schedule
 * itself. A task that is still runnable keeps its place at the front of its
 * ready list unless its timeslice is used up.
 */
static void schedule(void)
{
    struct task_t *prev = current;
    struct task_t *next = NULL;

    if (irq_in_handler())
        panic("sched: blocking call in an interrupt handler");

    need_resched = 0;
    if (prev->state == TASK_RUNNING) {
        prev->state = TASK_READY;
        if (prev->slice) {
            list_push_front(&ready[prev->priority], &prev->node);
        } else {
            prev->slice = TASK_SLICE_TICKS;
            list_push_back(&ready[prev->priority], &prev->node);
        }
    }

    for (unsigned priority = TASK_PRIORITY_COUNT; priority-- > 0 && !next;)
        next = task_of(ready[priority].first);
    if (!next)
        panic("sched: nothing to run");

    list_remove(&ready[next->priority], &next->node);
    next->state = TASK_RUNNING;
    if (next != prev) {
        current = next;
        switch_to(&prev->ctx, &next->ctx);
    }
}

uint64_t sched_lock(void)
{
    return irq_save();
}

/*
 * A caller that had interrupts off is an interrupt handler or is inside
 * some other critical section, and must not be switched out here. Its
 * reschedule happens at the end of the next interrupt instead.
 */
void sched_unlock(uint64_t flags)
{
    if (need_resched && (flags & PSTATE_IE))
        schedule();
    irq_restore(flags);
}

/* From the end of every interrupt, with interrupts off. */
void sched_preempt(void)
{
    if (need_resched)
        schedule();
}

void sched_tick(void)
{
    uint64_t now = timer_ticks();

    for (;;) {
        struct task_t *task = sleeper_of(sleepers.first);

        if (!task || task->wake_tick > now)
            break;
        unblock(task);
    }

    if (current->slice)
        current->slice--;
    if (!current->slice) {
        if (ready[current->priority].first)
            need_resched = 1;
        else
            current->slice = TASK_SLICE_TICKS;
    }
}

/* The extra tick covers the part of the current tick that is already gone. */
uint64_t sched_deadline(uint64_t timeout_ms)
{
    if (timeout_ms == 0 || timeout_ms == WAIT_FOREVER)
        return timeout_ms;
    return timer_ticks() + timer_ms_to_ticks(timeout_ms) + 1;
}

int sched_wait(struct wait_queue_t *queue, uint64_t deadline)
{
    struct task_t *self = current;

    if (deadline <= timer_ticks())
        return E_TIMEOUT;

    self->state = TASK_BLOCKED;
    self->wait_result = E_TIMEOUT;
    self->wake_tick = deadline;
    if (queue)
        wait_queue_add(queue, self);
    if (deadline != WAIT_FOREVER)
        sleepers_add(self);
    schedule();
    return self->wait_result;
}

struct task_t *sched_wake_one(struct wait_queue_t *queue)
{
    struct task_t *task = task_of(queue->tasks.first);

    if (task) {
        task->wait_result = E_OK;
        unblock(task);
    }
    return task;
}

void sched_set_priority(struct task_t *task, unsigned priority)
{
    if (task->priority == priority)
        return;

    if (task->state == TASK_READY) {
        list_remove(&ready[task->priority], &task->node);
        task->priority = priority;
        make_ready(task);
    } else if (task->wait_queue) {
        struct wait_queue_t *queue = task->wait_queue;

        list_remove(&queue->tasks, &task->node);
        task->priority = priority;
        wait_queue_add(queue, task);
    } else {
        task->priority = priority;
    }
    if (task == current)
        need_resched = 1;
}

static void task_free(struct task_t *task)
{
    stack_unmap(task->slot);
    pmm_free_pages(task->stack, TASK_STACK_PAGES);
    kfree(task);
}

/* Frees dead tasks; otherwise spins, since the IIi cannot halt. */
static void idle(void *arg)
{
    for (;;) {
        uint64_t flags = sched_lock();
        struct task_t *task = task_of(dead.first);

        if (task)
            list_remove(&dead, &task->node);
        sched_unlock(flags);

        if (task)
            task_free(task);
        else
            cpu_relax();
    }
}

void sched_init(void)
{
    boot_task = (struct task_t){
        .name = "boot",
        .state = TASK_RUNNING,
        .priority = TASK_PRIORITY_SYSTEM,
        .base_priority = TASK_PRIORITY_SYSTEM,
        .slice = TASK_SLICE_TICKS,
    };
    current = &boot_task;
    next_id = 1;

    /* A previous run (exit, then boot) may have left stack pages in the TLB. */
    for (uint64_t va = STACK_AREA; va < STACK_AREA + STACK_SLOTS * STACK_SLOT_PAGES * PAGE_SIZE;
         va += PAGE_SIZE)
        ASI_WRITE(va | MMU_DEMAP_NUCLEUS, ASI_DMMU_DEMAP, 0);

    if (!task_create("idle", idle, NULL, TASK_PRIORITY_IDLE))
        panic("sched: cannot create the idle task");
}

/* Where every new task starts (via task_trampoline), interrupts off. */
void task_start(void);
void task_start(void)
{
    struct task_t *self = current;

    irq_enable();
    self->entry(self->arg);
    task_exit();
}

/*
 * The first switch_to into a new task returns to task_trampoline with its
 * caller's window filled from a zeroed save area at the top of the stack,
 * so %fp is 0 and backtraces stop there.
 */
static void context_init(struct context_t *ctx, void *stack_top)
{
    uint64_t sp = (uint64_t)stack_top - FRAME_SIZE;
    uint64_t *save_area = (uint64_t *)sp;

    for (unsigned i = 0; i < FRAME_SIZE / 8; i++)
        save_area[i] = 0;
    ctx->sp = sp - STACK_BIAS;
    ctx->pc = (uint64_t)task_trampoline - 8;
}

struct task_t *task_create(const char *name, void (*entry)(void *arg),
                           void *arg, unsigned priority)
{
    struct task_t *task;
    uint64_t stack;
    uint64_t flags;
    int slot;

    if (priority >= TASK_PRIORITY_COUNT)
        return NULL;
    task = kzalloc(sizeof *task);
    if (!task)
        return NULL;
    stack = pmm_alloc_pages(TASK_STACK_PAGES);
    if (!stack) {
        kfree(task);
        return NULL;
    }
    slot = stack_map(stack);
    if (slot < 0) {
        pmm_free_pages(stack, TASK_STACK_PAGES);
        kfree(task);
        return NULL;
    }

    task->name = name;
    task->priority = priority;
    task->base_priority = priority;
    task->slice = TASK_SLICE_TICKS;
    task->stack = stack;
    task->slot = (unsigned)slot;
    task->entry = entry;
    task->arg = arg;
    context_init(&task->ctx,
                 (void *)(slot_base(task->slot) + STACK_SLOT_PAGES * PAGE_SIZE));

    flags = sched_lock();
    task->id = next_id++;
    make_ready(task);
    sched_unlock(flags);
    return task;
}

struct task_t *task_current(void)
{
    return current;
}

void task_yield(void)
{
    uint64_t flags = sched_lock();

    current->slice = 0;
    schedule();
    sched_unlock(flags);
}

void task_exit(void)
{
    struct task_t *self = current;

    sched_lock();
    if (self->mutexes_held)
        panic("sched: %s exited holding a mutex", self->name);
    self->state = TASK_DEAD;
    if (self->stack)
        list_push_back(&dead, &self->node);
    schedule();
    panic("sched: dead task resumed");
}

/*
 * Like task_exit, but for a task that must not run another instruction of
 * its own: no mutex check (task_fault did it) and interrupts already off.
 */
void task_kill_current(void)
{
    struct task_t *self = current;

    self->state = TASK_DEAD;
    list_push_back(&dead, &self->node);
    schedule();
    panic("sched: killed task resumed");
}

void task_sleep_until(uint64_t tick)
{
    uint64_t flags = sched_lock();

    sched_wait(NULL, tick);
    sched_unlock(flags);
}

void task_sleep_ms(uint64_t ms)
{
    uint64_t flags = sched_lock();

    sched_wait(NULL, sched_deadline(ms));
    sched_unlock(flags);
}
