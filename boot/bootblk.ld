OUTPUT_FORMAT("elf64-sparc")
OUTPUT_ARCH(sparc:v9a)
ENTRY(_start)

PHDRS
{
    image PT_LOAD FLAGS(7);
}

SECTIONS
{
    . = 0x4000;
    .text : {
        KEEP(*(.text.start))
        *(.text .text.*)
        *(.rodata .rodata.*)
        *(.data .data.*)
        *(.bss .bss.*)
        *(COMMON)
    } :image

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
