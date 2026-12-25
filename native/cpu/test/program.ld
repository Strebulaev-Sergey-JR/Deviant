SECTIONS {
    . = 0x10000000;
    .text : { *(.text.run) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }
    .bss : { *(.bss .bss.*) *(COMMON) }
    /DISCARD/ : { *(.note .note.* .comment .eh_frame) }
}
