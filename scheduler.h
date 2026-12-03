#ifndef SCHEDULER_H
#define SCHEDULER_H

#include "types.h"

#define SCHEDULER_DEFAULT_QUANTUM 10U
#define SCHEDULER_AGING_INTERVAL  50U

int scheduler_set_quantum(uint32_t ticks);
uint32_t scheduler_get_quantum(void);
void scheduler_start(void);
void scheduler_yield(void);
void scheduler_reschedule(void);
void scheduler_tick(void);
uint32_t scheduler_ticks(void);

#endif
