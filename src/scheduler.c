#include "scheduler.h"
#include "interrupts.h"
#include "process.h"

extern void arch_context_switch(uint32_t **old_stack, uint32_t *new_stack);

static volatile uint32_t total_ticks;
static volatile uint32_t configured_quantum = SCHEDULER_DEFAULT_QUANTUM;
static volatile uint32_t remaining_quantum = SCHEDULER_DEFAULT_QUANTUM;
static uint32_t previous_process_index;
static uint32_t *bootstrap_stack;

static uint32_t effective_priority(const process_t *process)
{
    if (process->entry == process_idle)
    {
        return 0;
    }

    uint32_t aging_bonus = process->waiting_ticks / SCHEDULER_AGING_INTERVAL;
    uint32_t priority = process->base_priority + aging_bonus;

    return priority > PROCESS_MAX_PRIORITY ? PROCESS_MAX_PRIORITY : priority;
}

static process_t *select_ready(void)
{
    process_t *chosen_process = NULL;
    uint32_t highest_priority = 0;
    uint32_t count = process_table_size();
    uint32_t step;

    for (step = 1; step <= count; step++)
    {
        uint32_t index = (previous_process_index + step) % count;
        process_t *current_candidate = process_at(index);
        uint32_t priority;

        if (current_candidate == NULL ||
            current_candidate->state != PROCESS_READY ||
            current_candidate->entry == process_idle)
        {
            continue;
        }

        priority = effective_priority(current_candidate);

        if (chosen_process == NULL || priority > highest_priority)
        {
            chosen_process = current_candidate;
            highest_priority = priority;
        }
    }

    if (chosen_process != NULL)
    {
        return chosen_process;
    }

    for (step = 1; step <= count; step++)
    {
        uint32_t index = (previous_process_index + step) % count;
        process_t *current_candidate = process_at(index);

        if (current_candidate != NULL &&
            current_candidate->state == PROCESS_READY &&
            current_candidate->entry == process_idle)
        {
            return current_candidate;
        }
    }

    return NULL;
}

static uint32_t process_index(const process_t *process)
{
    uint32_t i;

    for (i = 0; i < process_table_size(); i++)
    {
        if (process_at(i) == process)
        {
            return i;
        }
    }

    return 0;
}

int scheduler_set_quantum(uint32_t ticks)
{
    uint32_t flags;

    if (ticks == 0 || ticks > 10000U)
    {
        return -1;
    }

    flags = irq_save();
    configured_quantum = ticks;
    remaining_quantum = ticks;
    irq_restore(flags);

    return 0;
}

uint32_t scheduler_get_quantum(void)
{
    uint32_t flags = irq_save();
    uint32_t quantum = configured_quantum;

    irq_restore(flags);
    return quantum;
}

uint32_t scheduler_ticks(void)
{
    return total_ticks;
}

void scheduler_start(void)
{
    process_t *next_process;
    uint32_t flags = irq_save();

    next_process = select_ready();

    if (next_process == NULL)
    {
        irq_restore(flags);
        return;
    }

    next_process->state = PROCESS_CURRENT;
    next_process->waiting_ticks = 0;
    process_set_current(next_process);
    previous_process_index = process_index(next_process);
    remaining_quantum = configured_quantum;

    arch_context_switch(&bootstrap_stack, next_process->saved_stack);
    irq_restore(flags);
}

void scheduler_reschedule(void)
{
    process_t *previous_process;
    process_t *next_process;
    uint32_t flags = irq_save();
    uint32_t **old_stack;

    previous_process = process_current();

    if (previous_process != NULL &&
        previous_process->state == PROCESS_CURRENT)
    {
        previous_process->state = PROCESS_READY;
    }

    next_process = select_ready();

    if (next_process == NULL)
    {
        if (previous_process != NULL &&
            (previous_process->state == PROCESS_READY ||
             previous_process->state == PROCESS_CURRENT))
        {
            next_process = previous_process;
        }
        else
        {
            irq_restore(flags);

            for (;;)
            {
                __asm__ volatile("sti; hlt");
            }
        }
    }

    next_process->state = PROCESS_CURRENT;
    next_process->waiting_ticks = 0;
    process_set_current(next_process);
    previous_process_index = process_index(next_process);
    remaining_quantum = configured_quantum;

    if (previous_process != next_process)
    {
        old_stack = previous_process == NULL ? &bootstrap_stack : &previous_process->saved_stack;

        arch_context_switch(old_stack, next_process->saved_stack);
    }

    process_reap_terminated();
    irq_restore(flags);
}

void scheduler_yield(void)
{
    scheduler_reschedule();
}

void scheduler_tick(void)
{
    uint32_t i;
    process_t *current_process = process_current();

    total_ticks++;

    for (i = 0; i < process_table_size(); i++)
    {
        process_t *waiting_process = process_at(i);

        if (waiting_process != NULL &&
            waiting_process->entry != process_idle &&
            waiting_process->state == PROCESS_READY &&
            waiting_process->waiting_ticks != 0xFFFFFFFFU)
        {
            waiting_process->waiting_ticks++;
        }
    }

    if (current_process == NULL)
    {
        return;
    }

    if (remaining_quantum > 0)
    {
        remaining_quantum--;
    }

    if (remaining_quantum == 0)
    {
        scheduler_reschedule();
    }
}
