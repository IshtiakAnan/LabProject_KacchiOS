/* boot.S - Multiboot header + entry point */
.section .multiboot
.align 4
.long 0x1BADB002                    /* magic */
.long 0x00000000                    /* flags */
.long -(0x1BADB002 + 0x00000000)   /* checksum */

.section .bss
.align 16
stack_bottom:
    .skip 16384                     /* 16KB stack */
stack_top:
.align 4
.global multiboot_info_ptr
.global multiboot_magic
multiboot_info_ptr:
    .skip 4
multiboot_magic:
    .skip 4

.section .text
.global start
.extern kmain

start:
    cli                             /* disable interrupts */
    mov $stack_top, %esp           /* set up stack */
    mov %eax, %edx
    mov %ebx, %esi
    
    /* Clear BSS section */
    mov $__bss_start, %edi
    mov $__bss_end, %ecx
    sub %edi, %ecx
    xor %al, %al
    cld
    rep stosb

    mov %esi, multiboot_info_ptr
    mov %edx, multiboot_magic
    
    call kmain                      /* jump to C kernel */
    
.halt:
    cli
    hlt
    jmp .halt
