/* kernel.c - Kernel startup and serial shell process */
#include "types.h"
#include "interrupts.h"
#include "memory.h"
#include "process.h"
#include "scheduler.h"
#include "serial.h"

#define MAX_INPUT 128

extern uint32_t multiboot_info_ptr;
extern uint32_t multiboot_magic;

static int32_t consumer_pid;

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

static void shell_process(void *argument) {
    char input[MAX_INPUT];
    int pos = 0;

    (void)argument;
    for (;;) {
        serial_puts("kacchiOS> ");
        pos = 0;
        for (;;) {
            char c = serial_getc();

            if (c == '\r' || c == '\n') {
                input[pos] = '\0';
                serial_puts("\n");
                break;
            } else if ((c == '\b' || c == 0x7F) && pos > 0) {
                pos--;
                serial_puts("\b \b");
            } else if (c >= 32 && c < 127 && pos < MAX_INPUT - 1) {
                input[pos++] = c;
                serial_putc(c);
            }
        }

        if (pos > 0) {
            serial_puts("You typed: ");
            serial_puts(input);
            serial_puts("\n");
        }
    }
}

// producer: sends 0,1,2.. to consumer, yields if consumer queue is full
static void producer_process(void *arg) {
    uint32_t val = (uint32_t)(uintptr_t)arg;
    while (1) {
        if (process_send(consumer_pid, val) == 0)
            val++;
        else
            scheduler_yield();
    }
}

// consumer: waits for a msg and prints it
static void consumer_process(void *arg) {
    uint32_t data;
    (void)arg;
    while (1) {
        if (process_receive(&data) != 0)
            continue;
        serial_puts("[IPC] received message ");
        print_u32(data);
        serial_puts("\n");
    }
}

// short-lived task that verifies returning from entry triggers process_exit
static void lifecycle_test_process(void *arg) {
    (void)arg;
    serial_puts("[process] one-shot task returning\n");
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
    int32_t producer_pid;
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

    if (process_create("serial-shell", shell_process, NULL, 3) < 0) {
        fail_stop("could not create serial shell process");
    }
    consumer_pid = process_create("ipc-consumer", consumer_process, NULL, 0);
    if (consumer_pid < 0) {
        fail_stop("could not create IPC consumer process");
    }
    producer_pid = process_create("ipc-producer", producer_process, NULL, 0);
    if (producer_pid < 0) {
        fail_stop("could not create IPC producer process");
    }
    lifecycle_pid = process_create("lifecycle-test",
                                   lifecycle_test_process, NULL, 1);
    if (lifecycle_pid < 0) {
        fail_stop("could not create lifecycle test process");
    }

    serial_puts("Heap manager ready; 100 Hz timer enabled.\n");
    serial_puts("Policy: priority round-robin, 10-tick quantum, aging.\n");
    serial_puts("IPC producer/consumer and serial shell are ready.\n\n");
    scheduler_start();
    fail_stop("scheduler returned unexpectedly");
}
