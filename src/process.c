#include "process.h"
#include "interrupts.h"
#include "memory.h"
#include "scheduler.h"

// static process table and active PCB pointer
static process_t processes[PROCESS_MAX_PROCESSES];
static process_t *current_process;
static int32_t next_pid = 1;

// copy up to 15 chars into the PCB name buffer
static void copy_name(char *dst, const char *src) {
    uint32_t len = 0;

    if (src == NULL) {
        dst[0] = '\0';
        return;
    }

    while (src[len] != '\0' && len < 15U) {
        dst[len] = src[len];
        len++;
    }
    dst[len] = '\0';
}

// find a free slot or a terminated PCB whose stack was already reaped
static int32_t find_slot(void) {
    uint32_t slot;

    for (slot = 0; slot < PROCESS_MAX_PROCESSES; slot++) {
        process_t *p = &processes[slot];
        if (p->state == PROCESS_UNUSED ||
            (p->state == PROCESS_TERMINATED && p->stack_base == NULL)) {
            return (int32_t)slot;
        }
    }
    return -1;
}

// clear all PCB slots and spawn the fallback idle process
int process_init(void) {
    uint32_t irq_flags = irq_save();
    uint32_t idx;

    current_process = NULL;
    next_pid = 1;

    for (idx = 0; idx < PROCESS_MAX_PROCESSES; idx++) {
        process_t *p = &processes[idx];
        p->pid = -1;
        p->state = PROCESS_UNUSED;
        p->name[0] = '\0';
        p->entry = NULL;
        p->argument = NULL;
        p->stack_base = NULL;
        p->saved_stack = NULL;
        p->base_priority = 0;
        p->waiting_ticks = 0;
        p->message_head = 0;
        p->message_count = 0;
    }
    irq_restore(irq_flags);

    if (process_create("idle", process_idle, NULL, 0) < 0)
        return -1;

    return 0;
}

int process_create(const char *proc_name, process_entry_t entry_fn,
                   void *arg, uint32_t prio) {
    process_t *proc;
    uint32_t *stack_mem;
    uint32_t *top_sp;
    int32_t slot_idx;
    uint32_t irq_flags;

    if (entry_fn == NULL || prio > PROCESS_MAX_PRIORITY)
        return -1;

    // Reclaim exited stacks before allocating a new stack and PCB slot
    process_reap_terminated();

    // allocate 16 KB stack before disabling interrupts
    stack_mem = (uint32_t *)kmalloc(PROCESS_STACK_SIZE);
    if (stack_mem == NULL)
        return -1;

    irq_flags = irq_save();
    slot_idx = find_slot();
    if (slot_idx < 0) {
        irq_restore(irq_flags);
        kfree(stack_mem);
        return -1;
    }

    proc = &processes[slot_idx];
    proc->pid = next_pid++;
    proc->state = PROCESS_READY;
    copy_name(proc->name, proc_name);
    proc->entry = entry_fn;
    proc->argument = arg;
    proc->stack_base = stack_mem;
    proc->base_priority = prio;
    proc->waiting_ticks = 0;
    proc->message_head = 0;
    proc->message_count = 0;

    // x86 stack grows downward; align top to 16 bytes and build initial frame
    // matching arch_context_switch: edi, esi, ebx, ebp, eflags, return addr
    top_sp = (uint32_t *)(((uintptr_t)stack_mem + PROCESS_STACK_SIZE) & ~0xFU);
    *--top_sp = (uint32_t)(uintptr_t)process_bootstrap;
    *--top_sp = 0x00000002U;  // eflags with IF=0 until bootstrap runs sti
    *--top_sp = 0;            // ebp
    *--top_sp = 0;            // ebx
    *--top_sp = 0;            // esi
    *--top_sp = 0;            // edi
    proc->saved_stack = top_sp;

    irq_restore(irq_flags);
    return proc->pid;
}

// helper functions

process_t *process_current(void) {
    return current_process;
}

// find process by pid, skip unused slots
process_t *process_get(int32_t pid) {
    uint32_t idx;
    for (idx = 0; idx < PROCESS_MAX_PROCESSES; idx++) {
        process_t *p = &processes[idx];
        if (p->state != PROCESS_UNUSED && p->pid == pid)
            return p;
    }
    return NULL;
}

process_state_t process_get_state(int32_t pid) {
    process_t *p = process_get(pid);
    if (p == NULL) return PROCESS_UNUSED;
    return p->state;
}

const char *process_state_name(process_state_t state) {
    switch (state) {
        case PROCESS_UNUSED:     return "UNUSED";
        case PROCESS_READY:      return "READY";
        case PROCESS_CURRENT:    return "CURRENT";
        case PROCESS_BLOCKED:    return "BLOCKED";
        case PROCESS_TERMINATED: return "TERMINATED";
        default:                 return "UNKNOWN";
    }
}

process_entry_t process_get_entry(int32_t pid) {
    process_t *p = process_get(pid);
    if (p == NULL) return NULL;
    return p->entry;
}

void *process_get_argument(int32_t pid) {
    process_t *p = process_get(pid);
    if (p == NULL) return NULL;
    return p->argument;
}

const char *process_get_name(int32_t pid) {
    process_t *p = process_get(pid);
    if (p == NULL) return NULL;
    return p->name;
}

// get pcb by slot no. (used by scheduler)
process_t *process_at(uint32_t slot) {
    if (slot >= PROCESS_MAX_PROCESSES) return NULL;
    return &processes[slot];
}

uint32_t process_table_size(void) {
    return PROCESS_MAX_PROCESSES;
}

void process_set_current(process_t *p) {
    current_process = p;
}

// Reclaim stacks of terminated processes once we are running on a different stack
void process_reap_terminated(void) {
    uint32_t slot;
    uint32_t saved_flags = irq_save();

    for (slot = 0; slot < PROCESS_MAX_PROCESSES; slot++) {
        process_t *proc = &processes[slot];
        if (proc->state == PROCESS_TERMINATED &&
            proc->stack_base != NULL &&
            proc != current_process) {
            kfree(proc->stack_base);
            // Clear pointers to prevent double-free and allow find_slot() to reuse the PCB
            proc->stack_base = NULL;
            proc->saved_stack = NULL;
        }
    }
    irq_restore(saved_flags);
}

// entry wrapper for newly scheduled processes
void process_bootstrap(void) {
    process_t *cur;

    __asm__ volatile ("sti" : : : "memory");
    process_reap_terminated();

    cur = process_current();
    if (cur != NULL && cur->entry != NULL)
        cur->entry(cur->argument);

    // ensure returning from entry cleanly terminates the process
    process_exit();
}

void process_idle(void *arg) {
    (void)arg;
    while (1) {
        __asm__ volatile ("sti; hlt" : : : "memory");
    }
}

void process_exit(void) {
    process_t *cur = process_current();

    // idle must never exit
    if (cur == NULL || cur->entry == process_idle) {
        while (1) {
            __asm__ volatile ("cli; hlt");
        }
    }

    cur->state = PROCESS_TERMINATED;
    scheduler_reschedule();

    while (1) {
        __asm__ volatile ("cli; hlt");
    }
}

int process_kill(int32_t pid) {
    uint32_t saved_flags = irq_save();
    process_t *target = process_get(pid);

    if (target == NULL || target == current_process ||
        target->entry == process_idle ||
        target->state == PROCESS_UNUSED ||
        target->state == PROCESS_TERMINATED) {
        irq_restore(saved_flags);
        return -1;
    }

    target->state = PROCESS_TERMINATED;
    if (target->stack_base != NULL) {
        kfree(target->stack_base);
        target->stack_base = NULL;
        target->saved_stack = NULL;
    }
    irq_restore(saved_flags);
    return 0;
}

// ---- IPC ----
// every process has a circular queue of 8 msgs
// irq is off while we change the queue, so timer cant switch in between

int process_send(int32_t to_pid, uint32_t msg) {
    process_t *rcv;
    uint32_t pos;
    uint32_t old_flags = irq_save();

    rcv = process_get(to_pid);
    // cant send if no such process, its dead or idle, or queue is full
    if (rcv == NULL || rcv->state == PROCESS_TERMINATED ||
        rcv->entry == process_idle ||
        rcv->message_count >= PROCESS_IPC_CAPACITY) {
        irq_restore(old_flags);
        return -1;
    }

    // add msg at the end of queue
    pos = (rcv->message_head + rcv->message_count) % PROCESS_IPC_CAPACITY;
    rcv->messages[pos] = msg;
    rcv->message_count++;

    // receiver was waiting for a msg, wake it up
    if (rcv->state == PROCESS_BLOCKED)
        rcv->state = PROCESS_READY;

    irq_restore(old_flags);
    return 0;
}

int process_receive(uint32_t *out) {
    process_t *cur;
    uint32_t old_flags;

    if (out == NULL) return -1;

    old_flags = irq_save();
    cur = process_current();
    if (cur == NULL || cur->entry == process_idle) {  // idle should never wait
        irq_restore(old_flags);
        return -1;
    }

    // no msg yet: block and let others run, check again after wake up
    while (cur->message_count == 0) {
        cur->state = PROCESS_BLOCKED;
        scheduler_reschedule();
        cur = process_current();  // we come back here after send() wakes us
        if (cur == NULL || cur->state != PROCESS_CURRENT) {
            irq_restore(old_flags);
            return -1;
        }
    }

    // take the oldest msg and move head forward
    *out = cur->messages[cur->message_head];
    cur->message_head = (uint8_t)((cur->message_head + 1U) % PROCESS_IPC_CAPACITY);
    cur->message_count--;

    irq_restore(old_flags);
    return 0;
}
