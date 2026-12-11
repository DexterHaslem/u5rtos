#ifndef TASK_H
#define TASK_H

#include <stdint.h>

#include "asm.h"
#include "list.h"

#define TASK_STACK_PAGES (STACK_SLOT_PAGES - STACK_GUARD_PAGES) /* 16k */
#define TASK_SLICE_TICKS 1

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

struct context_t {
    uint64_t sp;
    uint64_t pc;
};

struct wait_queue_t;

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

struct task_t *task_create(const char *name, void (*entry)(void *arg),
                           void *arg, unsigned priority);
struct task_t *task_current(void);

void task_yield(void);
[[noreturn]] void task_exit(void);

[[noreturn]] void task_kill_current(void);

void task_sleep_ms(uint64_t ms);
void task_sleep_until(uint64_t tick);

#endif
