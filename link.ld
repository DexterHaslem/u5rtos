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

    .data : { *(.data .data.*) }

    .bss : {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(8);
        __bss_end = .;
    }

    . = ALIGN(8192);
    _kernel_end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
