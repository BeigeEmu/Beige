/* Beige: the host speed test's guest code, entry (loaded at 10000h, started
   in real mode at 1000:0000). Flat 32-bit segments, caches on, FPU ready,
   CR4.OSFXSR on a CPU with SSE (EBX = 1 from hostspeed.c). */
    .section .start, "ax"
    .globl _start
    .code16
_start:
    cli
    movw    %cs, %ax
    movw    %ax, %ds
    movl    %ebx, %esi
    lgdtl   (gdtr - _start)
    movl    %cr0, %eax
    andl    $0x9fffffff, %eax        /* CD, NW: caches on */
    orl     $0x00000023, %eax        /* PE, MP, NE */
    movl    %eax, %cr0
    ljmpl   $0x08, $flat
    .code32
flat:
    movw    $0x10, %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %ss
    movw    %ax, %fs
    movw    %ax, %gs
    movl    $0x00f00000, %esp
    fninit
    testl   %esi, %esi
    jz      1f
    movl    %cr4, %eax
    orl     $0x600, %eax
    movl    %eax, %cr4
1:  pushl   %esi
    call    _guest_main
2:  jmp     2b
    .balign 8
gdt:
    .quad   0
    .quad   0x00cf9a000000ffff
    .quad   0x00cf92000000ffff
gdtr:
    .word   23
    .long   gdt
