#ifndef INTERRUPTS_H
#define INTERRUPTS_H

#include "types.h"

int interrupts_init(uint32_t frequency_hz);
uint32_t irq_save(void);
void irq_restore(uint32_t flags);
void timer_interrupt_handler(void);

#endif
