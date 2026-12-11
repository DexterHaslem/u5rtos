#include "asm.h"

#define ASI_BLK_P 0xf0
#define FPRS_FEF  0x4

/*
 * fb_blkcopy(dst, src, len): 64-byte block stores, one pci burst each. dst and
 * src 64-byte aligned, len a nonzero multiple of 64. the kernel has no fp
 * state, so %f0-%f14 are free; interrupts stay off so nothing else uses them.
 */
        .text
        .global fb_blkcopy
        .balign 32
fb_blkcopy:
        rdpr    %pstate, %o4
        andn    %o4, PSTATE_IE, %o5
        or      %o5, PSTATE_PEF, %o5
        wrpr    %o5, 0, %pstate
        rd      %fprs, %o3
        wr      %g0, FPRS_FEF, %fprs
1:      ldd     [%o1 + 0x00], %f0
        ldd     [%o1 + 0x08], %f2
        ldd     [%o1 + 0x10], %f4
        ldd     [%o1 + 0x18], %f6
        ldd     [%o1 + 0x20], %f8
        ldd     [%o1 + 0x28], %f10
        ldd     [%o1 + 0x30], %f12
        ldd     [%o1 + 0x38], %f14
        stda    %f0, [%o0] ASI_BLK_P
        membar  #Sync                           ! real u5 drops bursts to the m64 otherwise
        add     %o1, 64, %o1
        subcc   %o2, 64, %o2
        bne,pt  %xcc, 1b
         add    %o0, 64, %o0
        membar  #Sync
        wr      %o3, 0, %fprs
        retl
         wrpr   %o4, 0, %pstate
