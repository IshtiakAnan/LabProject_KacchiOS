#include "process.h"
#include "interrupts.h"
#include "memory.h"
#include "scheduler.h"

static process_t processes[PROCESS_MAX_PROCESSES];
static process_t *current_process;
static int32_t next_pid = 1;

static void copy_name(char *destination, const char *source) {
    uint32_t i = 0;
    if (source == NULL) {
        destination[0] = '\0';
        return;
    }
    while (source[i] != '\0' && i < 15U) {
        destination[i] = source[i];
        i++;
    }
    destination[i] = '\0';
}

static int32_t find_slot(void) {
    uint32_t i;
    for (i = 0; i < PROCESS_MAX_PROCESSES; i++) {
        if (processes[i].state == PROCESS_UNUSED ||
            (processes[i].state == PROCESS_TERMINATED &&
             processes[i].stack_base == NULL)) {
            return (int32_t)i;
        }
    }
    return -1;
}

int process_init(void) {
    uint32_t flags = irq_save();
    uint32_t i;

    current_process = NULL;
    next_pid = 1;
    for (i = 0; i < PROCESS_MAX_PROCESSES; i++) {
        processes[i].pid = -1;
        processes[i].state = PROCESS_UNUSED;
        processes[i].name[0] = '\0';
        processes[i].entry = NULL;
        processes[i].argument = NULL;
        processes[i].stack_base = NULL;
        processes[i].saved_stack = NULL;
        processes[i].base_priority = 0;
        processes[i].waiting_ticks = 0;
        processes[i].message_head = 0;
        processes[i].message_count = 0;
    }
    irq_restore(flags);

    if (process_create("idle", process_idle, NULL, 0) < 0) {
        return -1;
    }
    return 0;
}

int process_create(const char *name, process_entry_t entry, void *argument,
                   uint32_t priority) {
    process_t *process;
    uint32_t *stack;
    uint32_t *sp;
    int32_t slot;
    uint32_t flags;

    if (entry == NULL || priority > PROCESS_MAX_PRIORITY) {
        return -1;
    }

    stack = (uint32_t *)kmalloc(PROCESS_STACK_SIZE);
    if (stack == NULL) {
        return -1;
    }

    flags = irq_save();
    slot = find_slot();
    if (slot < 0) {
        irq_restore(flags);
        kfree(stack);
        return -1;
    }

    process = &processes[slot];
    process->pid = next_pid++;
    process->state = PROCESS_READY;
    copy_name(process->name, name);
    process->entry = entry;
    process->argument = argument;
    process->stack_base = stack;
    process->base_priority = priority;
    process->waiting_ticks = 0;
    process->message_head = 0;
    process->message_count = 0;

    sp = (uint32_t *)(((uintptr_t)stack + PROCESS_STACK_SIZE) & ~0xFU);
    *--sp = (uint32_t)(uintptr_t)process_bootstrap;
    *--sp = 0x00000002U;
    *--sp = 0;
    *--sp = 0;
    *--sp = 0;
    *--sp = 0;
    process->saved_stack = sp;
    irq_restore(flags);
    return process->pid;
}

process_t *process_current(void) {
    return current_process;
}

process_t *process_get(int32_t pid) {
    uint32_t i;
    for (i = 0; i < PROCESS_MAX_PROCESSES; i++) {
        if (processes[i].pid == pid &&
            processes[i].state != PROCESS_UNUSED) {
            return &processes[i];
        }
    }
    return NULL;
}

process_state_t process_get_state(int32_t pid) {
    process_t *process = process_get(pid);
    return process == NULL ? PROCESS_UNUSED : process->state;
}

process_entry_t process_get_entry(int32_t pid) {
    process_t *process = process_get(pid);
    return process == NULL ? NULL : process->entry;
}

void *process_get_argument(int32_t pid) {
    process_t *process = process_get(pid);
    return process == NULL ? NULL : process->argument;
}

const char *process_get_name(int32_t pid) {
    process_t *process = process_get(pid);
    return process == NULL ? NULL : process->name;
}

process_t *process_at(uint32_t index) {
    if (index >= PROCESS_MAX_PROCESSES) {
        return NULL;
    }
    return &processes[index];
}

uint32_t process_table_size(void) {
    return PROCESS_MAX_PROCESSES;
}

void process_set_current(process_t *process) {
    current_process = process;
}

void process_reap_terminated(void) {
    uint32_t i;
    uint32_t flags = irq_save();
    for (i = 0; i < PROCESS_MAX_PROCESSES; i++) {
        process_t *process = &processes[i];
        if (process->state == PROCESS_TERMINATED &&
            process->stack_base != NULL && process != current_process) {
            kfree(process->stack_base);
            process->stack_base = NULL;
            process->saved_stack = NULL;
        }
    }
    irq_restore(flags);
}

void process_bootstrap(void) {
    process_t *process;
    __asm__ volatile ("sti" : : : "memory");
    process_reap_terminated();
    process = process_current();
    if (process != NULL && process->entry != NULL) {
        process->entry(process->argument);
    }
    process_exit();
}

void process_idle(void *argument) {
    (void)argument;
    for (;;) {
        __asm__ volatile ("sti; hlt" : : : "memory");
    }
}

void process_exit(void) {
    process_t *process = process_current();
    if (process == NULL || process->entry == process_idle) {
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }

    process->state = PROCESS_TERMINATED;
    scheduler_reschedule();
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

int process_send(int32_t destination_pid, uint32_t message) {
    process_t *destination;
    uint32_t flags = irq_save();

    destination = process_get(destination_pid);
    if (destination == NULL || destination->state == PROCESS_TERMINATED ||
        destination->entry == process_idle ||
        destination->message_count >= PROCESS_IPC_CAPACITY) {
        irq_restore(flags);
        return -1;
    }

    destination->messages[(destination->message_head +
                           destination->message_count) %
                          PROCESS_IPC_CAPACITY] = message;
    destination->message_count++;
    if (destination->state == PROCESS_BLOCKED) {
        destination->state = PROCESS_READY;
    }
    irq_restore(flags);
    return 0;
}

int process_receive(uint32_t *message) {
    process_t *process;
    uint32_t flags;

    if (message == NULL) {
        return -1;
    }

    flags = irq_save();
    process = process_current();
    if (process == NULL || process->entry == process_idle) {
        irq_restore(flags);
        return -1;
    }

    while (process->message_count == 0) {
        process->state = PROCESS_BLOCKED;
        scheduler_reschedule();
        process = process_current();
        if (process == NULL || process->state != PROCESS_CURRENT) {
            irq_restore(flags);
            return -1;
        }
    }

    *message = process->messages[process->message_head];
    process->message_head =
        (uint8_t)((process->message_head + 1U) % PROCESS_IPC_CAPACITY);
    process->message_count--;
    irq_restore(flags);
    return 0;
}
