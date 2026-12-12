OUTPUT_FORMAT("elf64-sparc")
OUTPUT_ARCH(sparc:v9a)
ENTRY(_start)

PHDRS
{
    image PT_LOAD FLAGS(7);
}

SECTIONS
{
    . = 0x400000;
    _kernel_start = .;

    .text : {
        KEEP(*(.text.traptable))     /* 32k aligned, first */
        KEEP(*(.text.entry))
        *(.text .text.*)
    } :image
    _etext = .;

    .rodata : { *(.rodata .rodata.*) }

    .drivers : {
        __drivers_start = .;
        KEEP(*(.drivers))
        __drivers_end = .;
    }

    /* bss lives in .data so the file covers the whole image: obp maps it all */
    .data : {
        *(.data .data.*)
        . = ALIGN(16);
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(8);
        __bss_end = .;
        BYTE(0)
        . = ALIGN(8192);
    }
    _kernel_end = .;

    /* install payload (src/payload.S): still loaded by obp, but past
       _kernel_end so mmu_init doesn't lock tlb entries for it */
    .payload : {
        KEEP(*(.payload))
        . = ALIGN(8192);
    }
    _image_end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
