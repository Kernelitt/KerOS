ENTRY(_start)
OUTPUT_FORMAT("elf32-i386")
OUTPUT_ARCH(i386)

KVBASE = 0xC0000000;
KPBASE = 0x00100000;

SECTIONS
{
    . = KVBASE + KPBASE;
    __kernel_vstart = .;

    .text : AT(ADDR(.text) - KVBASE) {
        KEEP(*(.text.boot))
        *(.text .text.*)
    }
    .rodata : AT(ADDR(.rodata) - KVBASE) { *(.rodata .rodata.*) }
    .data   : AT(ADDR(.data)   - KVBASE) { *(.data .data.*) }

    .bss (NOLOAD) : {
        . = ALIGN(4096);
        __bss_start = .;
        *(.bss.boot)
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    }

    . = ALIGN(4096);
    __kernel_vend = .;
    __kernel_size = __kernel_vend - __kernel_vstart;

    /DISCARD/ : { *(.comment) *(.note .note.*) *(.eh_frame*) }
}