/*
 * ELF entry from OBP. OBP has loaded us at our link address with its own
 * mappings, its own trap table and the MMU on, and passes the client
 * interface entry point in %o4.
 */
#include "asm.h"

        .section .text.entry, "ax"
        .global _start
_start:
        /*
         * QEMU's firmware enters a -kernel image through an alias at
         * 0x40004000 (it mimics SILO); get onto the link address. With a
         * real OBP boot this jumps to the next instruction.
         */
        sethi   %hi(1f), %g1
        or      %g1, %lo(1f), %g1
        jmp     %g1
         nop
1:
        /* Clear .bss using registers only; %o4 is kept. */
        sethi   %hi(__bss_start), %o0
        or      %o0, %lo(__bss_start), %o0
        sethi   %hi(__bss_end), %o1
        or      %o1, %lo(__bss_end), %o1
2:      cmp     %o0, %o1
        bgeu,pn %xcc, 3f
         nop
        stx     %g0, [%o0]
        ba,pt   %xcc, 2b
         add    %o0, 8, %o0
3:
        sethi   %hi(cif_entry), %o0
        stx     %o4, [%o0 + %lo(cif_entry)]
        rdpr    %tba, %o1
        sethi   %hi(obp_tba), %o0
        stx     %o1, [%o0 + %lo(obp_tba)]

        sethi   %hi(boot_stack_top), %o0
        or      %o0, %lo(boot_stack_top), %o0
        sub     %o0, STACK_BIAS + FRAME_SIZE, %sp

        wrpr    %g0, PSTATE_PRIV, %pstate      ! interrupts off, no FPU
        call    kmain
         nop
4:      ba,a    4b

        .bss
        .balign 16
        .global boot_stack, boot_stack_top
boot_stack:     .skip 16384
boot_stack_top:
