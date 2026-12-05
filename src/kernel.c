/* kernel.c - Kernel startup, boot demo, and interactive serial shell */
#include "types.h"
#include "interrupts.h"
#include "memory.h"
#include "process.h"
#include "scheduler.h"
#include "serial.h"
#include "string.h"

#define MAX_INPUT 128
#define MAX_ARGS  4

extern uint32_t multiboot_info_ptr;
extern uint32_t multiboot_magic;

static int32_t shell_pid = -1;
static int32_t ipc_consumer_pid = -1;
static volatile uint32_t pending_tasks = 0;

static void print_u32(uint32_t value) {
    char digits[10];
    uint32_t count = 0;

    if (value == 0) {
        serial_putc('0');
        return;
    }
    while (value > 0 && count < sizeof(digits)) {
        digits[count++] = (char)('0' + value % 10U);
        value /= 10U;
    }
    while (count > 0) {
        serial_putc(digits[--count]);
    }
}

static void print_padded_str(const char *str, uint32_t width) {
    uint32_t len = (uint32_t)strlen(str);
    serial_puts(str);
    while (len < width) {
        serial_putc(' ');
        len++;
    }
}

static void print_padded_u32(uint32_t value, uint32_t width) {
    uint32_t tmp = value;
    uint32_t len = (value == 0) ? 1U : 0U;
    while (tmp > 0) {
        tmp /= 10U;
        len++;
    }
    print_u32(value);
    while (len < width) {
        serial_putc(' ');
        len++;
    }
}

static int parse_u32(const char *str, uint32_t *out) {
    uint32_t val = 0;
    uint32_t idx = 0;

    if (str == NULL || str[0] == '\0' || out == NULL) {
        return -1;
    }

    while (str[idx] != '\0') {
        char c = str[idx];
        uint32_t digit;
        if (c < '0' || c > '9') {
            return -1;
        }
        digit = (uint32_t)(c - '0');
        if (val > (0xFFFFFFFFU - digit) / 10U) {
            return -1;
        }
        val = val * 10U + digit;
        idx++;
    }

    *out = val;
    return 0;
}

static int tokenize(char *line, char *argv[], int max_args) {
    int argc = 0;
    char *p = line;

    while (*p != '\0' && argc < max_args) {
        while (*p == ' ' || *p == '\t') {
            *p++ = '\0';
        }
        if (*p == '\0') {
            break;
        }
        argv[argc++] = p;
        while (*p != '\0' && *p != ' ' && *p != '\t') {
            p++;
        }
    }
    return argc;
}

static void demo_task_done(void) {
    uint32_t flags = irq_save();
    if (pending_tasks > 0) {
        pending_tasks--;
    }
    if (pending_tasks == 0 && shell_pid > 0) {
        process_send(shell_pid, 1U);
    }
    irq_restore(flags);
}

static void drain_shell_messages(void) {
    uint32_t msg;
    process_t *self = process_current();

    while (self != NULL) {
        uint32_t flags = irq_save();
        uint8_t count = self->message_count;
        irq_restore(flags);
        if (count == 0) {
            break;
        }
        process_receive(&msg);
    }
}

static void wait_for_pending_tasks(void) {
    uint32_t msg;

    for (;;) {
        uint32_t flags = irq_save();
        uint32_t remaining = pending_tasks;
        irq_restore(flags);
        if (remaining == 0) {
            break;
        }
        if (process_receive(&msg) != 0) {
            scheduler_yield();
        }
    }
    drain_shell_messages();
    process_reap_terminated();
}

/* Short-lived task verifying returning from entry triggers process_exit */
static void lifecycle_test_process(void *arg) {
    process_t *self = process_current();
    (void)arg;
    serial_puts("[demo] lifecycle-test (pid=");
    if (self != NULL) {
        print_u32((uint32_t)self->pid);
    }
    serial_puts(") running and returning\n");
    demo_task_done();
}

/* Finite IPC producer: sends `count` messages, yielding if queue is full */
static void producer_process(void *arg) {
    uint32_t count = (uint32_t)(uintptr_t)arg;
    uint32_t val = 0;

    while (val < count) {
        if (process_send(ipc_consumer_pid, val) == 0) {
            val++;
        } else {
            scheduler_yield();
        }
    }
    serial_puts("[IPC] producer sent ");
    print_u32(count);
    serial_puts(" messages\n");
    demo_task_done();
}

/* Finite IPC consumer: receives `count` messages and prints them */
static void consumer_process(void *arg) {
    uint32_t count = (uint32_t)(uintptr_t)arg;
    uint32_t received = 0;
    uint32_t data;

    while (received < count) {
        if (process_receive(&data) != 0) {
            continue;
        }
        serial_puts("[IPC] received message ");
        print_u32(data);
        serial_puts("\n");
        received++;
    }
    demo_task_done();
}

/* Silent background worker for observing scheduling/aging and testing `kill` */
static void bg_worker_process(void *arg) {
    (void)arg;
    for (;;) {
        __asm__ volatile ("sti; hlt" : : : "memory");
    }
}

/* High-priority busy task for aging demonstration */
static void sched_hog_process(void *arg) {
    uint32_t duration_ticks = (uint32_t)(uintptr_t)arg;
    uint32_t start_tick = scheduler_ticks();

    serial_puts("[sched] hog (prio=3) started at tick ");
    print_u32(start_tick);
    serial_puts("\n");

    while (scheduler_ticks() - start_tick < duration_ticks) {
        __asm__ volatile ("sti; hlt" : : : "memory");
    }

    serial_puts("[sched] hog (prio=3) finished at tick ");
    print_u32(scheduler_ticks());
    serial_puts("\n");
    demo_task_done();
}

/* Low-priority task boosted by aging while hog occupies CPU */
static void sched_low_process(void *arg) {
    (void)arg;
    serial_puts("[sched] low (prio=0) ran at tick ");
    print_u32(scheduler_ticks());
    serial_puts(" via aging!\n");
    demo_task_done();
}

static int start_ipc_batch(uint32_t count, uint32_t prio) {
    int32_t prod_pid;
    uint32_t flags = irq_save();
    pending_tasks += 2U;
    irq_restore(flags);

    ipc_consumer_pid = process_create("ipc-consumer", consumer_process,
                                      (void *)(uintptr_t)count, prio);
    if (ipc_consumer_pid < 0) {
        flags = irq_save();
        pending_tasks -= 2U;
        irq_restore(flags);
        return -1;
    }

    prod_pid = process_create("ipc-producer", producer_process,
                              (void *)(uintptr_t)count, prio);
    if (prod_pid < 0) {
        process_kill(ipc_consumer_pid);
        flags = irq_save();
        pending_tasks -= 2U;
        irq_restore(flags);
        return -1;
    }

    return 0;
}

static void cmd_help(void) {
    serial_puts("Available commands:\n");
    serial_puts("  help            Show this command list\n");
    serial_puts("  ps              Show ticks, quantum, and process table\n");
    serial_puts("  mem             Show heap usage and block stats\n");
    serial_puts("  memtest         Test kmalloc, splitting, kfree, and coalescing\n");
    serial_puts("  ipc [count]     Run finite IPC producer/consumer (default 5)\n");
    serial_puts("  schedtest       Demonstrate priority scheduling and aging\n");
    serial_puts("  bg [prio]       Spawn a silent background worker (default prio 0)\n");
    serial_puts("  kill <pid>      Terminate a background process and free its stack\n");
    serial_puts("  quantum [ticks] Get or set scheduler time quantum (1..10000)\n");
    serial_puts("  ticks           Show elapsed 100 Hz timer ticks\n");
}

static void cmd_ps(void) {
    uint32_t i;
    uint32_t count = process_table_size();

    serial_puts("Ticks: ");
    print_u32(scheduler_ticks());
    serial_puts(" | Quantum: ");
    print_u32(scheduler_get_quantum());
    serial_puts(" ticks\n");

    serial_puts("PID  NAME            STATE       PRIO WAIT   IPC  STACK\n");
    for (i = 0; i < count; i++) {
        process_t *p = process_at(i);
        if (p == NULL || p->state == PROCESS_UNUSED) {
            continue;
        }
        print_padded_u32((uint32_t)p->pid, 5);
        print_padded_str(p->name, 16);
        print_padded_str(process_state_name(p->state), 12);
        print_padded_u32(p->base_priority, 5);
        print_padded_u32(p->waiting_ticks, 7);
        print_u32(p->message_count);
        serial_putc('/');
        print_padded_u32(PROCESS_IPC_CAPACITY, 3);
        serial_puts(p->stack_base != NULL ? "16KB\n" : "freed\n");
    }
}

static void print_mem_stats(const char *label, const memory_stats_t *st) {
    serial_puts(label);
    serial_puts(": total=");
    print_u32((uint32_t)st->total_bytes);
    serial_puts(" B, used=");
    print_u32((uint32_t)st->used_bytes);
    serial_puts(" B, free=");
    print_u32((uint32_t)st->free_bytes);
    serial_puts(" B, blocks=");
    print_u32(st->total_blocks);
    serial_puts(" (free=");
    print_u32(st->free_blocks);
    serial_puts(")\n");
}

static void cmd_mem(void) {
    memory_stats_t st;
    if (memory_get_stats(&st) != 0) {
        serial_puts("Error: could not read heap statistics.\n");
        return;
    }
    print_mem_stats("Heap", &st);
}

static void cmd_memtest(void) {
    memory_stats_t st;
    size_t free_before;
    void *a;
    void *b;
    void *c;

    if (memory_get_stats(&st) != 0) {
        serial_puts("Heap stats unavailable.\n");
        return;
    }
    free_before = st.free_bytes;
    print_mem_stats("Before alloc", &st);

    a = kmalloc(128);
    b = kmalloc(256);
    c = kmalloc(64);
    if (a == NULL || b == NULL || c == NULL) {
        serial_puts("Allocation failed.\n");
        kfree(a);
        kfree(b);
        kfree(c);
        return;
    }
    memory_get_stats(&st);
    print_mem_stats("After 3 allocs", &st);

    /* Free out of order (middle, first, last) to exercise bidirectional coalescing */
    if (kfree(b) != 0 || kfree(a) != 0) {
        serial_puts("Unexpected kfree failure.\n");
        kfree(c);
        return;
    }
    memory_get_stats(&st);
    print_mem_stats("After freeing b,a", &st);

    if (kfree(c) != 0 || kfree(c) != -1 || kfree((void *)(uintptr_t)0x1234U) != -1) {
        serial_puts("Double-free or invalid pointer guard failed.\n");
        return;
    }
    memory_get_stats(&st);
    print_mem_stats("After freeing c", &st);

    if (st.free_bytes == free_before) {
        serial_puts("PASS: all memory reclaimed and coalesced.\n");
    } else {
        serial_puts("FAIL: free memory mismatch after coalescing.\n");
    }
}

static void cmd_ipc(int argc, char *argv[]) {
    uint32_t count = 5U;

    if (argc >= 2) {
        if (parse_u32(argv[1], &count) != 0 || count == 0 || count > 32U) {
            serial_puts("Usage: ipc [count] (1..32)\n");
            return;
        }
    }

    drain_shell_messages();
    if (start_ipc_batch(count, 4U) != 0) {
        serial_puts("Failed to create IPC demo processes.\n");
        return;
    }
    wait_for_pending_tasks();
    serial_puts("IPC batch finished and stacks reclaimed.\n");
}

static void cmd_schedtest(void) {
    uint32_t flags;
    int32_t hog_pid;
    int32_t low_pid;

    if (scheduler_get_quantum() > 50U) {
        serial_puts("Note: quantum > 50; lower quantum (e.g. 'quantum 10') to observe aging preemption.\n");
    }

    drain_shell_messages();
    flags = irq_save();
    pending_tasks += 2U;
    irq_restore(flags);

    hog_pid = process_create("sched-hog", sched_hog_process, (void *)(uintptr_t)180U, 3U);
    low_pid = process_create("sched-low", sched_low_process, NULL, 0U);
    if (hog_pid < 0 || low_pid < 0) {
        if (hog_pid >= 0) process_kill(hog_pid);
        if (low_pid >= 0) process_kill(low_pid);
        flags = irq_save();
        pending_tasks -= 2U;
        irq_restore(flags);
        serial_puts("Failed to create scheduler test processes.\n");
        return;
    }

    wait_for_pending_tasks();
    serial_puts("Scheduler test complete.\n");
}

static void cmd_bg(int argc, char *argv[]) {
    uint32_t prio = 0U;
    int32_t pid;

    if (argc >= 2) {
        if (parse_u32(argv[1], &prio) != 0 || prio > PROCESS_MAX_PRIORITY) {
            serial_puts("Usage: bg [prio] (0..10)\n");
            return;
        }
    }

    pid = process_create("bg-worker", bg_worker_process, NULL, prio);
    if (pid < 0) {
        serial_puts("Failed to spawn background worker (process table or heap full).\n");
        return;
    }
    serial_puts("Spawned bg-worker pid=");
    print_u32((uint32_t)pid);
    serial_puts(" prio=");
    print_u32(prio);
    serial_puts(" (use 'ps' to inspect, 'kill ");
    print_u32((uint32_t)pid);
    serial_puts("' to stop).\n");
}

static void cmd_kill(int argc, char *argv[]) {
    uint32_t pid;
    if (argc < 2 || parse_u32(argv[1], &pid) != 0) {
        serial_puts("Usage: kill <pid>\n");
        return;
    }
    if (process_kill((int32_t)pid) != 0) {
        serial_puts("Cannot kill pid ");
        print_u32(pid);
        serial_puts(" (invalid, idle, current shell, or already terminated).\n");
        return;
    }
    serial_puts("Terminated pid ");
    print_u32(pid);
    serial_puts("; stack reclaimed. Free heap: ");
    print_u32((uint32_t)memory_available());
    serial_puts(" B\n");
}

static void cmd_quantum(int argc, char *argv[]) {
    uint32_t ticks;
    if (argc < 2) {
        serial_puts("Current quantum: ");
        print_u32(scheduler_get_quantum());
        serial_puts(" ticks\n");
        return;
    }
    if (parse_u32(argv[1], &ticks) != 0 || scheduler_set_quantum(ticks) != 0) {
        serial_puts("Invalid quantum (allowed: 1..10000 ticks).\n");
        return;
    }
    serial_puts("Quantum set to ");
    print_u32(ticks);
    serial_puts(" ticks\n");
}

static void execute_command(char *line) {
    char *argv[MAX_ARGS];
    int argc = tokenize(line, argv, MAX_ARGS);

    if (argc == 0) {
        return;
    }

    if (strcmp(argv[0], "help") == 0) {
        cmd_help();
    } else if (strcmp(argv[0], "ps") == 0) {
        cmd_ps();
    } else if (strcmp(argv[0], "mem") == 0) {
        cmd_mem();
    } else if (strcmp(argv[0], "memtest") == 0) {
        cmd_memtest();
    } else if (strcmp(argv[0], "ipc") == 0) {
        cmd_ipc(argc, argv);
    } else if (strcmp(argv[0], "schedtest") == 0) {
        cmd_schedtest();
    } else if (strcmp(argv[0], "bg") == 0) {
        cmd_bg(argc, argv);
    } else if (strcmp(argv[0], "kill") == 0) {
        cmd_kill(argc, argv);
    } else if (strcmp(argv[0], "quantum") == 0) {
        cmd_quantum(argc, argv);
    } else if (strcmp(argv[0], "ticks") == 0) {
        serial_puts("Ticks: ");
        print_u32(scheduler_ticks());
        serial_puts(" (100 Hz)\n");
    } else {
        serial_puts("Unknown command: ");
        serial_puts(argv[0]);
        serial_puts(" (type 'help')\n");
    }
}

static void read_line(char *buf, int max_len) {
    int pos = 0;
    static int last_was_cr = 0;

    for (;;) {
        char c = serial_getc();

        if (c == '\n' && last_was_cr) {
            last_was_cr = 0;
            continue;
        }
        last_was_cr = 0;

        if (c == '\r' || c == '\n') {
            if (c == '\r') {
                last_was_cr = 1;
            }
            buf[pos] = '\0';
            serial_puts("\n");
            return;
        } else if ((c == '\b' || c == 0x7F) && pos > 0) {
            pos--;
            serial_puts("\b \b");
        } else if (c >= 32 && c < 127 && pos < max_len - 1) {
            buf[pos++] = c;
            serial_putc(c);
        }
    }
}

static void shell_process(void *argument) {
    char input[MAX_INPUT];
    (void)argument;

    /* Wait for finite startup demo tasks to complete before printing the prompt */
    wait_for_pending_tasks();
    serial_puts("Boot demo complete. Type 'help' for commands.\n\n");

    for (;;) {
        serial_puts("kacchiOS> ");
        read_line(input, MAX_INPUT);
        execute_command(input);
    }
}

static void fail_stop(const char *reason) {
    serial_puts("Kernel startup failed: ");
    serial_puts(reason);
    serial_puts("\n");
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

void kmain(void) {
    size_t free_before;
    void *test_blk_a;
    void *test_blk_b;
    int32_t lifecycle_pid;
    int memory_result;

    serial_init();
    serial_puts("\n========================================\n");
    serial_puts("    kacchiOS - Minimal Baremetal OS\n");
    serial_puts("========================================\n");

    memory_result = memory_init(multiboot_info_ptr, multiboot_magic);
    if (memory_result != 0) {
        serial_puts("Multiboot memory setup error ");
        print_u32((uint32_t)(-memory_result));
        serial_puts("\n");
        fail_stop("Multiboot memory information is unavailable");
    }
    serial_puts("Memory manager initialized.\n");

    /* Verify allocation guards, deallocation, double-free rejection, and coalescing */
    free_before = memory_available();
    if (kmalloc(0) != NULL || kfree((void *)(uintptr_t)0x1234U) != -1) {
        fail_stop("heap guard self-check failed");
    }

    test_blk_a = kmalloc(32);
    test_blk_b = kmalloc(96);
    if (test_blk_a == NULL || test_blk_b == NULL) {
        fail_stop("heap allocation self-check failed");
    }

    if (kfree(test_blk_a) != 0 || kfree(test_blk_b) != 0 || kfree(test_blk_a) != -1) {
        fail_stop("heap free/double-free self-check failed");
    }

    if (memory_available() != free_before) {
        fail_stop("heap coalescing self-check failed");
    }
    serial_puts("Heap self-check passed.\n");

    if (process_init() != 0) {
        fail_stop("could not initialize process table");
    }
    serial_puts("Process manager initialized.\n");
    if (interrupts_init(100) != 0) {
        fail_stop("could not initialize timer interrupts");
    }
    serial_puts("Timer interrupt initialized.\n");
    if (scheduler_set_quantum(10) != 0) {
        fail_stop("invalid scheduler time quantum");
    }

    shell_pid = process_create("serial-shell", shell_process, NULL, 3);
    if (shell_pid < 0) {
        fail_stop("could not create serial shell process");
    }

    /* Run finite startup demo (lifecycle + 4 IPC messages) before entering interactive shell */
    pending_tasks = 1U;
    lifecycle_pid = process_create("lifecycle-test", lifecycle_test_process, NULL, 5);
    if (lifecycle_pid < 0) {
        fail_stop("could not create lifecycle test process");
    }
    if (start_ipc_batch(4U, 4U) != 0) {
        fail_stop("could not create boot IPC demo processes");
    }

    serial_puts("Heap manager ready; 100 Hz timer enabled.\n");
    serial_puts("Policy: priority round-robin, 10-tick quantum, aging.\n");
    serial_puts("Running startup lifecycle + IPC demo...\n\n");
    scheduler_start();
    fail_stop("scheduler returned unexpectedly");
}
