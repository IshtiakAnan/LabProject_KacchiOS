.section .text
.global timer_irq_stub
.type timer_irq_stub, @function
.extern timer_interrupt_handler

timer_irq_stub:
    pusha
    cld
    call timer_interrupt_handler
    popa
    iret
