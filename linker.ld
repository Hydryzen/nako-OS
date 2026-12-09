
ENTRY(kmain)

SECTIONS
{
    . = 0x100000;

    __kernel_start = .;

    .text :
    {
        KEEP(*(.text.entry))
        *(.text*)
    }

    .rodata :
    {
        *(.rodata*)
    }

    .data :
    {
        *(.data*)
    }

    .bss :
    {
        *(COMMON)
        *(.bss*)
    }

    . = ALIGN(4096);
    __kernel_end = .;
}
