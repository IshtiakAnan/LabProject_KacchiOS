.section .text
.global arch_context_switch
.type arch_context_switch, @function

arch_context_switch:
    pushfl
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi

    movl 24(%esp), %eax
    movl %esp, (%eax)
    movl 28(%esp), %esp

    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    popfl
    ret
