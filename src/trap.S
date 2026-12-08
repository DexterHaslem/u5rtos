/*
 * Trap table, window spill/fill, the TLB miss fast path, the generic trap
 * entry/exit, the context switch, and the OBP call gate.
 *
 * Only kernel code ever runs (no user mode, no other address spaces), every
 * stack is a 64-bit biased stack, and WSTATE is 0, so there is exactly one
 * kind of spill and one kind of fill.
 */
#include "asm.h"

        .register %g2, #scratch
        .register %g3, #scratch

/* ---------------------------------------------------------------- table */

/* Every entry is 8 instructions (32 bytes). */
.macro GEN target
        ba,pt   %xcc, \target
         nop
        .balign 32
.endm

.macro GENS target, count
        .rept \count
        GEN \target
        .endr
.endm

/* clean_window: 4 entries. Zero the new window, count it as clean. */
.macro CLEAN_WINDOW
        rdpr    %cleanwin, %l0
        inc     %l0
        wrpr    %l0, 0, %cleanwin
        clr %l0; clr %l1; clr %l2; clr %l3; clr %l4; clr %l5; clr %l6; clr %l7
        clr %o0; clr %o1; clr %o2; clr %o3; clr %o4; clr %o5; clr %o6; clr %o7
        retry
.endm

/* spill_0_normal / fill_0_normal: 4 entries each. */
.macro SPILL
        stx %l0, [%sp + STACK_BIAS + 0x00]
        stx %l1, [%sp + STACK_BIAS + 0x08]
        stx %l2, [%sp + STACK_BIAS + 0x10]
        stx %l3, [%sp + STACK_BIAS + 0x18]
        stx %l4, [%sp + STACK_BIAS + 0x20]
        stx %l5, [%sp + STACK_BIAS + 0x28]
        stx %l6, [%sp + STACK_BIAS + 0x30]
        stx %l7, [%sp + STACK_BIAS + 0x38]
        stx %i0, [%sp + STACK_BIAS + 0x40]
        stx %i1, [%sp + STACK_BIAS + 0x48]
        stx %i2, [%sp + STACK_BIAS + 0x50]
        stx %i3, [%sp + STACK_BIAS + 0x58]
        stx %i4, [%sp + STACK_BIAS + 0x60]
        stx %i5, [%sp + STACK_BIAS + 0x68]
        stx %i6, [%sp + STACK_BIAS + 0x70]
        stx %i7, [%sp + STACK_BIAS + 0x78]
        saved
        retry
.endm

.macro FILL
        ldx [%sp + STACK_BIAS + 0x00], %l0
        ldx [%sp + STACK_BIAS + 0x08], %l1
        ldx [%sp + STACK_BIAS + 0x10], %l2
        ldx [%sp + STACK_BIAS + 0x18], %l3
        ldx [%sp + STACK_BIAS + 0x20], %l4
        ldx [%sp + STACK_BIAS + 0x28], %l5
        ldx [%sp + STACK_BIAS + 0x30], %l6
        ldx [%sp + STACK_BIAS + 0x38], %l7
        ldx [%sp + STACK_BIAS + 0x40], %i0
        ldx [%sp + STACK_BIAS + 0x48], %i1
        ldx [%sp + STACK_BIAS + 0x50], %i2
        ldx [%sp + STACK_BIAS + 0x58], %i3
        ldx [%sp + STACK_BIAS + 0x60], %i4
        ldx [%sp + STACK_BIAS + 0x68], %i5
        ldx [%sp + STACK_BIAS + 0x70], %i6
        ldx [%sp + STACK_BIAS + 0x78], %i7
        restored
        retry
.endm

/*
 * fast_data_access_MMU_miss: 4 entries, runs on the MMU globals.
 *
 * Two things are mapped lazily. The direct map: physical address P is at
 * virtual DMAP_BASE + P (0xfffff80000000000, the bottom of the upper half of
 * the IIi's 44-bit VA space), and each miss there gets a 4MB cacheable,
 * writable TTE, right here. Task stacks: those misses go to dmiss_stack,
 * which looks the page up in stack_ttes. The kernel image is in locked TLB
 * entries (mmu.c), so anything else that misses is a fault.
 */
.macro DMISS slow
        mov     MMU_TAG_ACCESS, %g1
        ldxa    [%g1] ASI_DMMU, %g2             ! faulting VA | context
        sethi   %hi(0xfffff800), %g3
        sllx    %g3, 32, %g3                    ! DMAP_BASE
        sub     %g2, %g3, %g4                   ! physical address
        srlx    %g4, 40, %g5
        brnz,pn %g5, 1f                         ! below DMAP, or past 1 TB
         srlx   %g4, 22, %g4
        sllx    %g4, 22, %g4                    ! 4MB aligned
        sethi   %hi(0xe0000000), %g5
        sllx    %g5, 32, %g5                    ! V | size 4MB
        or      %g5, TTE_CP | TTE_CV | TTE_P | TTE_W, %g5
        or      %g4, %g5, %g4
        stxa    %g4, [%g0] ASI_DTLB_DATA_IN
        retry
1:      ba,pt   %xcc, \slow
         nop
.endm

.macro HALF gen, slow
        GENS    \gen, 0x24              ! 0x000 - 0x023
        CLEAN_WINDOW                    ! 0x024 - 0x027
        .balign 128
        GENS    \gen, 0x68 - 0x28       ! 0x028 - 0x067: includes the
                                        ! interrupt levels and vector,
                                        ! which go to the C dispatcher
        DMISS   \slow                   ! 0x068 - 0x06b
        .balign 128
        GENS    \gen, 0x80 - 0x6c       ! 0x06c - 0x07f
        SPILL                           ! 0x080 - 0x083
        .balign 128
        GENS    \gen, 0xc0 - 0x84       ! 0x084 - 0x0bf
        FILL                            ! 0x0c0 - 0x0c3
        .balign 128
        GENS    \gen, 0x200 - 0xc4      ! 0x0c4 - 0x1ff
.endm

        .section .text.traptable, "ax"
        .balign 32768
        .global trap_table
trap_table:
        HALF    trap_common, dmiss_stack0     ! traps taken at TL 0
        .org    trap_table + 0x4000
        HALF    trap_fault, dmiss_stack1      ! traps taken at TL > 0
        .org    trap_table + 0x8000

/* ------------------------------------------------------- generic entry */

        .text

/*
 * Data TLB miss outside the direct map, on the MMU globals with %g2 = the
 * tag access register. Task stacks live at STACK_AREA, one STACK_SLOT_PAGES
 * slot each, and stack_ttes holds one TTE per page of the area; guard pages
 * have none. stack_ttes is in the kernel image, which is locked in the TLB,
 * so reading it cannot miss.
 */
.macro DMISS_STACK fault
        mov     1, %g3
        sllx    %g3, STACK_AREA_SHIFT, %g3
        sub     %g2, %g3, %g4
        srlx    %g4, 13, %g4                    ! page index in the area
        set     STACK_SLOTS * STACK_SLOT_PAGES, %g5
        cmp     %g4, %g5
        bgeu,pn %xcc, \fault
         sllx   %g4, 3, %g4
        sethi   %hi(stack_ttes), %g5
        or      %g5, %lo(stack_ttes), %g5
        ldx     [%g5 + %g4], %g4
        brgez,pn %g4, \fault                    ! no V bit: guard page
         nop
        stxa    %g4, [%g0] ASI_DTLB_DATA_IN
        retry
.endm

dmiss_stack0:
        DMISS_STACK trap_fault
dmiss_stack1:
        DMISS_STACK trap_fault

/*
 * Every trap that is not an interrupt, and every trap taken at TL > 0, is a
 * fault: something the code that took it did wrong. Faults never return.
 * Note what happened in fault_info, throw away the trapped task's register
 * windows (its stack may be the problem), and call task_fault on a stack of
 * its own. task_fault kills the task, or panics.
 */
        .global trap_fault
trap_fault:
        sethi   %hi(fault_info), %l0            ! the trapped window's
        or      %l0, %lo(fault_info), %l0       ! locals are dead now
        rdpr    %tl, %l1
        stx     %l1, [%l0 + FI_TL]
        rdpr    %tt, %l1
        stx     %l1, [%l0 + FI_TT]
        rdpr    %tpc, %l1
        stx     %l1, [%l0 + FI_TPC]
        rdpr    %tnpc, %l1
        stx     %l1, [%l0 + FI_TNPC]
        rdpr    %tstate, %l1
        stx     %l1, [%l0 + FI_TSTATE]
        wrpr    %g0, 1, %tl                     ! the outermost trap
        rdpr    %tt, %l1
        stx     %l1, [%l0 + FI_TT1]
        rdpr    %tpc, %l1
        stx     %l1, [%l0 + FI_TPC1]
        rdpr    %tstate, %l1
        stx     %l1, [%l0 + FI_TSTATE1]
        stx     %o0, [%l0 + FI_O + 0x00]
        stx     %o1, [%l0 + FI_O + 0x08]
        stx     %o2, [%l0 + FI_O + 0x10]
        stx     %o3, [%l0 + FI_O + 0x18]
        stx     %o4, [%l0 + FI_O + 0x20]
        stx     %o5, [%l0 + FI_O + 0x28]
        stx     %o6, [%l0 + FI_O + 0x30]
        stx     %o7, [%l0 + FI_O + 0x38]
        stx     %i6, [%l0 + FI_I6]
        stx     %i7, [%l0 + FI_I7]
        wrpr    %g0, PSTATE_PRIV, %pstate       ! normal globals, IE off
        stx     %g1, [%l0 + FI_G + 0x08]
        stx     %g2, [%l0 + FI_G + 0x10]
        stx     %g3, [%l0 + FI_G + 0x18]
        stx     %g4, [%l0 + FI_G + 0x20]
        stx     %g5, [%l0 + FI_G + 0x28]
        stx     %g6, [%l0 + FI_G + 0x30]
        stx     %g7, [%l0 + FI_G + 0x38]
        wrpr    %g0, 0, %tl
        /* Discard every resident window: none of them is coming back. */
        rdpr    %ver, %l1
        and     %l1, 0x1f, %l1                  ! NWINDOWS - 1
        sub     %l1, 1, %l2
        wrpr    %g0, 0, %canrestore
        wrpr    %g0, 0, %otherwin
        wrpr    %l2, 0, %cansave
        wrpr    %l1, 0, %cleanwin
        sethi   %hi(fault_stack_top), %l1
        or      %l1, %lo(fault_stack_top), %l1
        sub     %l1, STACK_BIAS + FRAME_SIZE, %sp
        mov     0, %fp
        call    task_fault
         mov    %l0, %o0
1:      ba,a    1b

/*
 * Interrupts (vector 0x60 and levels 1-15) go on to trap_irq; anything
 * else at TL 0 is a fault.
 */
        .global trap_common
trap_common:
        rdpr    %tt, %g1
        cmp     %g1, TT_INTERRUPT_VECTOR
        be,pt   %xcc, trap_irq
         sub    %g1, TT_INTERRUPT_LEVEL_1, %g1
        cmp     %g1, TT_INTERRUPT_LEVEL_15 - TT_INTERRUPT_LEVEL_1
        bleu,pt %xcc, trap_irq
         nop
        ba,pt   %xcc, trap_fault
         nop

/*
 * Entered at TL 1 on whichever global set the trap selected, in the trapped
 * code's window, on its stack. Build a trap frame on that stack, drop to
 * TL 0 on the normal globals with interrupts still off, and call
 * trap_dispatch(frame). C may switch tasks from there; when this task runs
 * again it returns here and carries on.
 */
trap_irq:
        save    %sp, -(FRAME_SIZE + TF_SIZE), %sp
        rdpr    %tstate, %l0
        rdpr    %tpc, %l1
        rdpr    %tnpc, %l2
        rd      %y, %l3
        rdpr    %tt, %l4
        add     %sp, STACK_BIAS + FRAME_SIZE, %l7
        stx     %l0, [%l7 + TF_TSTATE]
        stx     %l1, [%l7 + TF_TPC]
        stx     %l2, [%l7 + TF_TNPC]
        stx     %l3, [%l7 + TF_Y]
        stx     %l4, [%l7 + TF_TT]
        stx     %i0, [%l7 + TF_O + 0x00]
        stx     %i1, [%l7 + TF_O + 0x08]
        stx     %i2, [%l7 + TF_O + 0x10]
        stx     %i3, [%l7 + TF_O + 0x18]
        stx     %i4, [%l7 + TF_O + 0x20]
        stx     %i5, [%l7 + TF_O + 0x28]
        stx     %i6, [%l7 + TF_O + 0x30]
        stx     %i7, [%l7 + TF_O + 0x38]
        wrpr    %g0, PSTATE_PRIV, %pstate       ! normal globals, IE off
        stx     %g0, [%l7 + TF_G + 0x00]
        stx     %g1, [%l7 + TF_G + 0x08]
        stx     %g2, [%l7 + TF_G + 0x10]
        stx     %g3, [%l7 + TF_G + 0x18]
        stx     %g4, [%l7 + TF_G + 0x20]
        stx     %g5, [%l7 + TF_G + 0x28]
        stx     %g6, [%l7 + TF_G + 0x30]
        stx     %g7, [%l7 + TF_G + 0x38]
        wrpr    %g0, 0, %tl

        call    trap_dispatch
         mov    %l7, %o0

        ldx     [%l7 + TF_G + 0x08], %g1
        ldx     [%l7 + TF_G + 0x10], %g2
        ldx     [%l7 + TF_G + 0x18], %g3
        ldx     [%l7 + TF_G + 0x20], %g4
        ldx     [%l7 + TF_G + 0x28], %g5
        ldx     [%l7 + TF_G + 0x30], %g6
        ldx     [%l7 + TF_G + 0x38], %g7
        ldx     [%l7 + TF_TSTATE], %l0
        ldx     [%l7 + TF_TPC], %l1
        ldx     [%l7 + TF_TNPC], %l2
        ldx     [%l7 + TF_Y], %l3
        wr      %l3, 0, %y
        /* Carry the trap state across the restore on the alternate globals. */
        wrpr    %g0, PSTATE_PRIV | PSTATE_AG, %pstate
        mov     %l0, %g1
        mov     %l1, %g2
        mov     %l2, %g3
        restore                         ! may fill from the stack
        wrpr    %g0, 1, %tl
        /*
         * If this task was switched out and back in, its windows went
         * through memory and the trapped one is probably not the physical
         * window it was in, so TSTATE.CWP must be the current CWP.
         */
        rdpr    %cwp, %g4
        andn    %g1, 0x1f, %g1
        or      %g1, %g4, %g1
        wrpr    %g1, 0, %tstate
        wrpr    %g2, 0, %tpc
        wrpr    %g3, 0, %tnpc
        retry

/* ------------------------------------------------------ context switch */

/*
 * void switch_to(struct context_t *prev, struct context_t *next)
 *
 * flushw puts every window of the caller's task on its stack, so a task is
 * just its caller's %sp and return address. Loading the other task's into
 * %fp/%i7 and returning makes the restore fill its caller's window from its
 * stack, and the ret lands where it called switch_to.
 */
        .global switch_to
        .balign 32
switch_to:
        save    %sp, -FRAME_SIZE, %sp
        flushw
        stx     %fp, [%i0 + 0]
        stx     %i7, [%i0 + 8]
        ldx     [%i1 + 0], %fp
        ldx     [%i1 + 8], %i7
        ret
         restore

/* Where a new task's first switch_to returns to; see context_init. */
        .global task_trampoline
task_trampoline:
        call    task_start
         nop
1:      ba,a    1b

/* ------------------------------------------------------------ takeover */

/*
 * void trap_takeover(void *table)
 * Called once, with OBP's trap table still live: flush OBP's windows to its
 * own stacks while its handlers can still do it, then switch to ours.
 */
        .global trap_takeover
trap_takeover:
        rdpr    %pstate, %o5
        andn    %o5, PSTATE_IE, %o4
        wrpr    %o4, 0, %pstate
        flushw
        wrpr    %g0, 0, %wstate
        wrpr    %g0, 0, %otherwin
        rdpr    %ver, %o3
        and     %o3, 0x1f, %o3          ! MAXWIN = NWINDOWS - 1
        wrpr    %o3, 0, %cleanwin
        wrpr    %o0, 0, %tba
        wrpr    %g0, 0, %pil
        retl
         wrpr   %o5, 0, %pstate

/* ------------------------------------------------------------ OBP gate */

/*
 * int prom_call(uint64_t *args)
 *
 * OBP only knows its own mappings and its own trap table, so: interrupts
 * off (and PIL 15, and device interrupts held at Sabre by the caller, as
 * OBP's client interface may turn PSTATE.IE back on), flush our windows with our handlers (some are on direct-map stacks
 * OBP could not reach), put OBP's trap table back, run on a stack inside
 * the locked kernel image, and undo it all afterwards. args must also be in
 * the kernel image.
 */
        .global prom_call
prom_call:
        save    %sp, -FRAME_SIZE, %sp
        flushw
        rdpr    %pstate, %l0
        andn    %l0, PSTATE_IE, %l1
        wrpr    %l1, 0, %pstate
        rdpr    %pil, %l6                       ! in case OBP turns IE on:
        wrpr    %g0, 15, %pil                   ! no tick in OBP's table
        rdpr    %tba, %l2
        sethi   %hi(obp_tba), %l4
        ldx     [%l4 + %lo(obp_tba)], %l4
        wrpr    %l4, 0, %tba
        mov     %sp, %l3
        sethi   %hi(prom_stack_top), %l4
        or      %l4, %lo(prom_stack_top), %l4
        sub     %l4, STACK_BIAS + FRAME_SIZE, %sp
        sethi   %hi(cif_entry), %l5
        ldx     [%l5 + %lo(cif_entry)], %l5
        call    %l5
         mov    %i0, %o0
        mov     %l3, %sp
        wrpr    %l2, 0, %tba
        wrpr    %l6, 0, %pil
        wrpr    %l0, 0, %pstate
        ret
         restore %o0, %g0, %o0

/* ----------------------------------------------------------- TLB locks */

/*
 * int dtlb_lock(uint64_t va, uint64_t tte) / itlb_lock(...)
 *
 * Lock the TLB entry that maps va. If OBP's entry for it is already in the
 * TLB, set the lock bit on that entry in place, so there is never a moment
 * with zero or two entries for it (we may be running from that page).
 * Otherwise insert tte. Touches no memory: a miss in the middle would let
 * OBP insert a second entry. Returns 0 if it locked an existing entry.
 */
.macro TLB_LOCK data_access, tag_read, mmu, data_in, sync
        rdpr    %pstate, %o5
        andn    %o5, PSTATE_IE, %o4
        wrpr    %o4, 0, %pstate
        mov     0, %o3                          ! entry * 8
1:      ldxa    [%o3] \data_access, %o4
        brgez,pt %o4, 2f                        ! V clear
         nop
        ldxa    [%o3] \tag_read, %g2            ! VA | context
        srlx    %o4, 61, %g1
        and     %g1, 3, %g1                     ! page size code
        mulx    %g1, 3, %g1
        sethi   %hi(8192), %g3
        sllx    %g3, %g1, %g3
        sub     %g3, 1, %g3                     ! page offset mask
        andn    %g2, %g3, %g1
        andn    %o0, %g3, %g3
        cmp     %g1, %g3
        bne,pt  %xcc, 2f
         nop
        mov     MMU_TAG_ACCESS, %g1
        stxa    %g2, [%g1] \mmu
        \sync
        or      %o4, TTE_L, %o4
        stxa    %o4, [%o3] \data_access
        \sync
        wrpr    %o5, 0, %pstate
        retl
         mov    0, %o0
2:      add     %o3, 8, %o3
        cmp     %o3, 64 * 8
        bl,pt   %xcc, 1b
         nop
        mov     MMU_TAG_ACCESS, %g1
        stxa    %o0, [%g1] \mmu
        \sync
        stxa    %o1, [%g0] \data_in
        \sync
        wrpr    %o5, 0, %pstate
        retl
         mov    1, %o0
.endm

.macro DSYNC
        membar  #Sync
.endm

/* A store to an IMMU register takes effect at the next flush/done/retry. */
.macro ISYNC
        flush   %o7
.endm

        .global dtlb_lock
        .balign 512
dtlb_lock:
        TLB_LOCK ASI_DTLB_DATA_ACCESS, ASI_DTLB_TAG_READ, ASI_DMMU, ASI_DTLB_DATA_IN, DSYNC

        .global itlb_lock
        .balign 512
itlb_lock:
        TLB_LOCK ASI_ITLB_DATA_ACCESS, ASI_ITLB_TAG_READ, ASI_IMMU, ASI_ITLB_DATA_IN, ISYNC

/* ---------------------------------------------------------------- data */

        .data
        .balign 8
        .global cif_entry, obp_tba
cif_entry:      .xword 0
obp_tba:        .xword 0

        .bss
        .balign 16
prom_stack:     .skip 8192
prom_stack_top:
        .balign 16
fault_stack:    .skip 8192
fault_stack_top:
        .balign 8
        .global stack_ttes
stack_ttes:     .skip STACK_SLOTS * STACK_SLOT_PAGES * 8
        .global fault_info
fault_info:     .skip FI_SIZE
