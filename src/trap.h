#ifndef TRAP_H
#define TRAP_H

#include <stdint.h>

#include "asm.h"

/* Built by trap_common on the trapped task's stack; offsets in asm.h. */
struct trap_frame_t {
    uint64_t tstate;
    uint64_t tpc;
    uint64_t tnpc;
    uint64_t y;
    uint64_t tt;
    uint64_t pad;
    uint64_t g[8];
    uint64_t o[8];
};

static_assert(sizeof(struct trap_frame_t) == TF_SIZE);
static_assert(__builtin_offsetof(struct trap_frame_t, g) == TF_G);
static_assert(__builtin_offsetof(struct trap_frame_t, o) == TF_O);

/*
 * Filled in by trap_fault. tt/tpc/tnpc/tstate are the trap that faulted,
 * at TL tl; tt1/tpc1/tstate1 are the TL 1 trap it happened under (the same
 * one when tl is 1), whose TSTATE holds the task's own PSTATE.
 */
struct fault_info_t {
    uint64_t tl;
    uint64_t tt;
    uint64_t tpc;
    uint64_t tnpc;
    uint64_t tstate;
    uint64_t tt1;
    uint64_t tpc1;
    uint64_t tstate1;
    uint64_t g[8];
    uint64_t o[8];
    uint64_t i6;
    uint64_t i7;
};

static_assert(sizeof(struct fault_info_t) == FI_SIZE);
static_assert(__builtin_offsetof(struct fault_info_t, g) == FI_G);
static_assert(__builtin_offsetof(struct fault_info_t, o) == FI_O);
static_assert(__builtin_offsetof(struct fault_info_t, i6) == FI_I6);

/* Takes over the trap table from OBP. Call after mmu_init. */
void trap_init(void);

/* Called from trap_common for interrupts, with interrupts off, at TL 0. */
void trap_dispatch(struct trap_frame_t *frame);

/* Called from trap_fault on the fault stack. Never returns. */
[[noreturn]] void task_fault(struct fault_info_t *fault);

#endif
