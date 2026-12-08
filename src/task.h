#ifndef TASK_H
#define TASK_H

#include <stdint.h>

#include "asm.h"
#include "list.h"

#define TASK_STACK_PAGES (STACK_SLOT_PAGES - STACK_GUARD_PAGES) /* 16K */
#define TASK_SLICE_TICKS 1

/*
 * A ready system task always runs before any normal task, so drivers and
 * kernel services get the CPU the moment they want it. Tasks of the same
 * priority take turns, one timeslice each. Idle is for the idle task.
 */
enum {
    TASK_PRIORITY_IDLE,
    TASK_PRIORITY_NORMAL,
    TASK_PRIORITY_SYSTEM,
    TASK_PRIORITY_COUNT
};

enum {
    TASK_READY,
    TASK_RUNNING,
    TASK_BLOCKED,
    TASK_DEAD
};

/* A switched-out task: its caller's %sp (biased) and return address. */
struct context_t {
    uint64_t sp;
    uint64_t pc;
};

struct wait_queue_t;

/*
 * priority is above base_priority while the task holds a mutex that a more
 * important task wants. stack is the physical address of the stack pages
 * (0 for the boot task), mapped in stack slot slot. node links the task into
 * a ready list, a wait queue or the dead list; sleep_node into the
 * timeouts.
 */
struct task_t {
    const char *name;
    unsigned id;
    unsigned state;
    unsigned priority;
    unsigned base_priority;
    unsigned mutexes_held;
    unsigned slice;
    struct context_t ctx;
    uint64_t stack;
    unsigned slot;
    void (*entry)(void *arg);
    void *arg;
    struct list_node_t node;
    struct list_node_t sleep_node;
    struct wait_queue_t *wait_queue;
    uint64_t wake_tick;
    int wait_result;
};

/*
 * name is not copied. Returns NULL when out of memory. The task ends when
 * entry returns or it calls task_exit, and is freed soon after, so the
 * pointer is only good while the task is known to be alive.
 */
struct task_t *task_create(const char *name, void (*entry)(void *arg),
                           void *arg, unsigned priority);
struct task_t *task_current(void);

/* Gives up the rest of the timeslice to tasks of the same priority. */
void task_yield(void);
[[noreturn]] void task_exit(void);

/* From task_fault: the current task dies without running any more code. */
[[noreturn]] void task_kill_current(void);

/*
 * task_sleep_ms sleeps at least that long. task_sleep_until takes a
 * timer_ticks() value and is the one to use for periodic work, since the
 * time spent working does not add to the period.
 */
void task_sleep_ms(uint64_t ms);
void task_sleep_until(uint64_t tick);

#endif
