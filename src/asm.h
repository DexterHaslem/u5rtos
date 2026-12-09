/* Constants shared by the C code and the assembly. UltraSPARC-IIi only. */
#ifndef ASM_H
#define ASM_H

/* V9 ABI: %sp and %fp point 2047 bytes below the real frame. */
#define STACK_BIAS  2047
/* Window save area (16 regs) plus the 6 outgoing argument slots, rounded. */
#define FRAME_SIZE  192

#define PSTATE_AG   0x001
#define PSTATE_IE   0x002
#define PSTATE_PRIV 0x004
#define PSTATE_PEF  0x010
#define PSTATE_MG   0x400
#define PSTATE_IG   0x800

#define ASI_PHYS_USE_EC      0x14
#define ASI_PHYS_BYPASS_EC_E 0x15 /* uncached physical, for device registers */
#define ASI_PHYS_BYPASS_EC_E_L 0x1d /* the same, little-endian (PCI config space) */
#define ASI_INTR_RECEIVE     0x49
#define ASI_IMMU             0x50
#define ASI_ITLB_DATA_IN     0x54
#define ASI_ITLB_DATA_ACCESS 0x55
#define ASI_ITLB_TAG_READ    0x56
#define ASI_DMMU             0x58
#define ASI_DMMU_DEMAP       0x5f
#define ASI_DTLB_DATA_IN     0x5c
#define ASI_DTLB_DATA_ACCESS 0x5d
#define ASI_DTLB_TAG_READ    0x5e
#define ASI_INTR_R           0x7f

/* Registers in ASI_IMMU / ASI_DMMU. */
#define MMU_SFSR        0x18
#define MMU_SFAR        0x20
#define MMU_TAG_ACCESS  0x30

/* Demap address: VA | type (0 = page) | context select (nucleus). */
#define MMU_DEMAP_NUCLEUS 0x20

/* Low TTE bits. V and the size field live in the top bits (see mmu.h). */
#define TTE_L  0x40
#define TTE_CP 0x20
#define TTE_CV 0x10
#define TTE_P  0x04
#define TTE_W  0x02

/* Trap types the kernel handles. */
#define TT_INTERRUPT_LEVEL_1  0x41
#define TT_INTERRUPT_LEVEL_14 0x4e
#define TT_INTERRUPT_LEVEL_15 0x4f
#define TT_INTERRUPT_VECTOR   0x60

/* struct trap_frame_t, see trap.h. */
#define TF_TSTATE 0
#define TF_TPC    8
#define TF_TNPC   16
#define TF_Y      24
#define TF_TT     32
#define TF_G      48   /* %g0..%g7 */
#define TF_O      112  /* the trapped window's %o0..%o7 */
#define TF_SIZE   176

/* struct fault_info_t, see trap.h. */
#define FI_TL      0
#define FI_TT      8
#define FI_TPC     16
#define FI_TNPC    24
#define FI_TSTATE  32
#define FI_TT1     40
#define FI_TPC1    48
#define FI_TSTATE1 56
#define FI_G       64   /* %g0..%g7 */
#define FI_O       128  /* the trapped window's %o0..%o7 */
#define FI_I6      192
#define FI_I7      200
#define FI_SIZE    208

/*
 * Task stacks: slot n is at STACK_AREA + n * STACK_SLOT_PAGES pages, with
 * STACK_GUARD_PAGES unmapped pages at the bottom and the stack above them.
 */
#define STACK_AREA_SHIFT  42    /* 0x40000000000, in the lower VA half */
#define STACK_SLOTS       256
#define STACK_SLOT_PAGES  4
#define STACK_GUARD_PAGES 2

#endif
