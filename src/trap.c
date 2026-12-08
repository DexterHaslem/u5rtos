#include "trap.h"

#include "cpu.h"
#include "irq.h"
#include "kprintf.h"
#include "obp.h"
#include "sched.h"
#include "task.h"

extern char trap_table[];
void trap_takeover(void *table);

#define TSTATE_PSTATE_SHIFT 8
#define INTR_BUSY           0x20

static const char *trap_name(unsigned tt)
{
    switch (tt) {
    case 0x008: return "instruction access exception";
    case 0x010: return "illegal instruction";
    case 0x011: return "privileged opcode";
    case 0x020: return "fp disabled";
    case 0x028: return "division by zero";
    case 0x030: return "data access exception";
    case 0x032: return "data access error";
    case 0x034: return "mem address not aligned";
    case 0x064: return "instruction access MMU miss";
    case 0x068: return "data access MMU miss";
    case 0x06c: return "data access protection";
    default:
        if (tt >= 0x080 && tt < 0x100)
            return "window spill/fill";
        if (tt >= 0x100)
            return "trap instruction";
        return "";
    }
}

static void dump(const struct fault_info_t *f, const struct task_t *task)
{
    uint64_t sfsr = ASI_READ(MMU_SFSR, ASI_DMMU);
    uint64_t sfar = ASI_READ(MMU_SFAR, ASI_DMMU);
    uint64_t tag = ASI_READ(MMU_TAG_ACCESS, ASI_DMMU);

    kprintf("fault: trap %03lx (%s) in task %s (%u)\n", f->tt,
            trap_name((unsigned)f->tt), task->name, task->id);
    if (f->tl > 1)
        kprintf("  at TL %lu, under trap %03lx (%s) at %016lx\n", f->tl,
                f->tt1, trap_name((unsigned)f->tt1), f->tpc1);
    kprintf("  tpc %016lx  tnpc %016lx  tstate %016lx\n",
            f->tpc, f->tnpc, f->tstate);
    kprintf("  sfsr %016lx  sfar %016lx  tag %016lx\n", sfsr, sfar, tag);
    for (int i = 0; i < 8; i += 2)
        kprintf("  g%d %016lx  g%d %016lx    o%d %016lx  o%d %016lx\n",
                i, f->g[i], i + 1, f->g[i + 1], i, f->o[i], i + 1, f->o[i + 1]);
    kprintf("  i6 %016lx  i7 %016lx\n", f->i6, f->i7);
}

/*
 * A task that faults in its own code dies alone. The kernel cannot trust
 * its own state, and panics, when the fault came with interrupts off (in an
 * interrupt handler or inside a critical section, so something may be half
 * updated), in the boot or idle task, or in a task holding a mutex.
 */
void task_fault(struct fault_info_t *f)
{
    static int depth;
    struct task_t *task = task_current();
    uint64_t pstate = f->tstate1 >> TSTATE_PSTATE_SHIFT;

    if (depth++) {
        kprintf("fault: trap %03lx at %016lx while handling a fault\n",
                f->tt, f->tpc);
        prom_exit();
    }
    dump(f, task);

    if (!(pstate & PSTATE_IE) || irq_in_handler())
        panic("fault with interrupts off");
    if (!task->stack)
        panic("fault in the %s task", task->name);
    if (task->mutexes_held)
        panic("fault in %s while it holds a mutex", task->name);

    /* A device interrupt it was entering for is lost; let others in. */
    if (f->tt1 == TT_INTERRUPT_VECTOR &&
        (ASI_READ(0, ASI_INTR_RECEIVE) & INTR_BUSY)) {
        kprintf("fault: dropped an interrupt vector\n");
        ASI_WRITE(0, ASI_INTR_RECEIVE, 0);
    }

    kprintf("fault: killed %s\n", task->name);
    depth = 0;
    task_kill_current();
}

void trap_dispatch(struct trap_frame_t *frame)
{
    unsigned tt = (unsigned)frame->tt;

    if (tt == TT_INTERRUPT_VECTOR)
        irq_vector();
    else if (tt >= TT_INTERRUPT_LEVEL_1 && tt <= TT_INTERRUPT_LEVEL_15)
        irq_softint(tt - TT_INTERRUPT_LEVEL_1 + 1);
    else
        panic("trap_dispatch: unexpected trap %03x", tt);

    /* May switch tasks; this one carries on from here when it runs again. */
    sched_preempt();
}

void trap_init(void)
{
    trap_takeover(trap_table);
    kprintf("trap: table at %p\n", (void *)trap_table);
}
