#ifndef PROCESS_H
#define PROCESS_H

#include "types.h"

#define PROCESS_MAX_PROCESSES 16
#define PROCESS_STACK_SIZE    (16U * 1024U)
#define PROCESS_IPC_CAPACITY  8
#define PROCESS_MAX_PRIORITY  10U

// states of a process
typedef enum {
    PROCESS_UNUSED = 0,     // free slot
    PROCESS_READY = 1,      // waiting for cpu
    PROCESS_CURRENT = 2,    // running now
    PROCESS_BLOCKED = 3,    // waiting for a msg
    PROCESS_TERMINATED = 4  // done, stack freed later
} process_state_t;

typedef void (*process_entry_t)(void *);

typedef struct process {
    int32_t pid;
    process_state_t state;
    char name[16];
    process_entry_t entry;
    void *argument;
    void *stack_base;
    uint32_t *saved_stack;
    uint32_t base_priority;
    uint32_t waiting_ticks;
    uint32_t messages[PROCESS_IPC_CAPACITY];
    uint8_t message_head;
    uint8_t message_count;
} process_t;

int process_init(void);
int process_create(const char *name, process_entry_t entry, void *argument,
                   uint32_t priority);
void process_exit(void);
int process_send(int32_t destination_pid, uint32_t message);
int process_receive(uint32_t *message);
process_t *process_current(void);
process_t *process_get(int32_t pid);
process_state_t process_get_state(int32_t pid);
process_entry_t process_get_entry(int32_t pid);
void *process_get_argument(int32_t pid);
const char *process_get_name(int32_t pid);
process_t *process_at(uint32_t index);
uint32_t process_table_size(void);
void process_set_current(process_t *process);
void process_reap_terminated(void);
void process_bootstrap(void);
void process_idle(void *argument);

#endif
