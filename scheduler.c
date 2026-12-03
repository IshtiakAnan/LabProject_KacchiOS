#include "scheduler.h"
#include "interrupts.h"
#include "process.h"

extern void arch_context_switch(uint32_t **old_stack, uint32_t *new_stack);

static volatile uint32_t tick_count;
static volatile uint32_t time_quantum = SCHEDULER_DEFAULT_QUANTUM;
static volatile uint32_t quantum_remaining = SCHEDULER_DEFAULT_QUANTUM;
static uint32_t last_selected;
static uint32_t *bootstrap_stack;

static uint32_t effective_priority(const process_t *process) {
    if (process->entry == process_idle) {
        return 0;
    }
    uint32_t gained = process->waiting_ticks / SCHEDULER_AGING_INTERVAL;
    uint32_t priority = process->base_priority + gained;
    return priority > PROCESS_MAX_PRIORITY ?
           PROCESS_MAX_PRIORITY : priority;
}

static process_t *select_ready(void) {
    process_t *selected = NULL;
    uint32_t selected_priority = 0;
    uint32_t count = process_table_size();
    uint32_t step;

    for (step = 1; step <= count; step++) {
        uint32_t index = (last_selected + step) % count;
        process_t *candidate = process_at(index);
        uint32_t priority;

        if (candidate == NULL || candidate->state != PROCESS_READY ||
            candidate->entry == process_idle) {
            continue;
        }
        priority = effective_priority(candidate);
        if (selected == NULL || priority > selected_priority) {
            selected = candidate;
            selected_priority = priority;
        }
    }
    if (selected != NULL) {
        return selected;
    }

    for (step = 1; step <= count; step++) {
        uint32_t index = (last_selected + step) % count;
        process_t *candidate = process_at(index);
        if (candidate != NULL && candidate->state == PROCESS_READY &&
            candidate->entry == process_idle) {
            return candidate;
        }
    }
    return NULL;
}

static uint32_t process_index(const process_t *process) {
    uint32_t i;
    for (i = 0; i < process_table_size(); i++) {
        if (process_at(i) == process) {
            return i;
        }
    }
    return 0;
}

int scheduler_set_quantum(uint32_t ticks) {
    uint32_t flags;
    if (ticks == 0 || ticks > 10000U) {
        return -1;
    }
    flags = irq_save();
    time_quantum = ticks;
    quantum_remaining = ticks;
    irq_restore(flags);
    return 0;
}

uint32_t scheduler_get_quantum(void) {
    uint32_t flags = irq_save();
    uint32_t quantum = time_quantum;
    irq_restore(flags);
    return quantum;
}

uint32_t scheduler_ticks(void) {
    return tick_count;
}

void scheduler_start(void) {
    process_t *next;
    uint32_t flags = irq_save();

    next = select_ready();
    if (next == NULL) {
        irq_restore(flags);
        return;
    }

    next->state = PROCESS_CURRENT;
    next->waiting_ticks = 0;
    process_set_current(next);
    last_selected = process_index(next);
    quantum_remaining = time_quantum;
    arch_context_switch(&bootstrap_stack, next->saved_stack);
    irq_restore(flags);
}

void scheduler_reschedule(void) {
    process_t *old_process;
    process_t *next;
    uint32_t flags = irq_save();
    uint32_t **old_stack;

    old_process = process_current();
    if (old_process != NULL && old_process->state == PROCESS_CURRENT) {
        old_process->state = PROCESS_READY;
    }

    next = select_ready();
    if (next == NULL) {
        if (old_process != NULL &&
            (old_process->state == PROCESS_READY ||
             old_process->state == PROCESS_CURRENT)) {
            next = old_process;
        } else {
            irq_restore(flags);
            for (;;) {
                __asm__ volatile ("sti; hlt");
            }
        }
    }

    next->state = PROCESS_CURRENT;
    next->waiting_ticks = 0;
    process_set_current(next);
    last_selected = process_index(next);
    quantum_remaining = time_quantum;

    if (old_process != next) {
        old_stack = old_process == NULL ? &bootstrap_stack :
                    &old_process->saved_stack;
        arch_context_switch(old_stack, next->saved_stack);
    }

    process_reap_terminated();
    irq_restore(flags);
}

void scheduler_yield(void) {
    scheduler_reschedule();
}

void scheduler_tick(void) {
    uint32_t i;
    process_t *current = process_current();

    tick_count++;
    for (i = 0; i < process_table_size(); i++) {
        process_t *process = process_at(i);
        if (process != NULL && process->entry != process_idle &&
            process->state == PROCESS_READY &&
            process->waiting_ticks != 0xFFFFFFFFU) {
            process->waiting_ticks++;
        }
    }

    if (current == NULL) {
        return;
    }
    if (quantum_remaining > 0) {
        quantum_remaining--;
    }
    if (quantum_remaining == 0) {
        scheduler_reschedule();
    }
}
