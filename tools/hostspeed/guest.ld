SECTIONS
{
    . = 0x10000;
    .all : { *(.start) *(.text*) *(.rdata*) *(.data*) }
    . = 0x200000;
    .result : { *(.result*) }
    .bss : { *(.bss*) *(COMMON) }
    /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.drectve*) *(.idata*) *(.note*) }
}
