/* install payload: a ustar archive from tools/mkpayload.py, placed after
   _kernel_end by link.ld so it stays out of the locked tlb entries. */

        .section .payload, "a"
        .balign 512
        .global __payload_start, __payload_end
__payload_start:
#ifdef U5_PAYLOAD
        .incbin "payload.tar"
#endif
__payload_end:
