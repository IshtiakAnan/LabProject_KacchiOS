#include "interrupts.h"
#include "io.h"
#include "scheduler.h"

#define IDT_ENTRIES 256
#define PIC1_COMMAND 0x20
#define PIC1_DATA    0x21
#define PIC2_COMMAND 0xA0
#define PIC2_DATA    0xA1
#define PIT_COMMAND  0x43
#define PIT_CHANNEL0 0x40
#define PIT_INPUT_HZ 1193182U

typedef struct {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t zero;
    uint8_t attributes;
    uint16_t offset_high;
} __attribute__((packed)) idt_entry_t;

typedef struct {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed)) idt_pointer_t;

static idt_entry_t idt[IDT_ENTRIES];
extern void timer_irq_stub(void);

uint32_t irq_save(void) {
    uint32_t flags;
    __asm__ volatile ("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

void irq_restore(uint32_t flags) {
    if (flags & 0x200U) {
        __asm__ volatile ("sti" : : : "memory");
    } else {
        __asm__ volatile ("cli" : : : "memory");
    }
}

static void idt_set_gate(uint8_t vector, uint32_t handler, uint16_t selector) {
    idt[vector].offset_low = (uint16_t)(handler & 0xFFFFU);
    idt[vector].selector = selector;
    idt[vector].zero = 0;
    idt[vector].attributes = 0x8E;
    idt[vector].offset_high = (uint16_t)(handler >> 16);
}

static void pic_remap(void) {
    outb(PIC1_COMMAND, 0x11);
    outb(PIC2_COMMAND, 0x11);
    outb(PIC1_DATA, 0x20);
    outb(PIC2_DATA, 0x28);
    outb(PIC1_DATA, 0x04);
    outb(PIC2_DATA, 0x02);
    outb(PIC1_DATA, 0x01);
    outb(PIC2_DATA, 0x01);
    outb(PIC1_DATA, 0xFE);
    outb(PIC2_DATA, 0xFF);
}

int interrupts_init(uint32_t frequency_hz) {
    idt_pointer_t pointer;
    uint16_t code_selector;
    uint32_t divisor;
    uint32_t flags;
    uint32_t i;

    if (frequency_hz == 0 || frequency_hz > PIT_INPUT_HZ) {
        return -1;
    }

    flags = irq_save();
    for (i = 0; i < IDT_ENTRIES; i++) {
        idt[i].offset_low = 0;
        idt[i].selector = 0;
        idt[i].zero = 0;
        idt[i].attributes = 0;
        idt[i].offset_high = 0;
    }

    __asm__ volatile ("mov %%cs, %0" : "=r"(code_selector));
    idt_set_gate(0x20, (uint32_t)(uintptr_t)timer_irq_stub, code_selector);
    pointer.limit = sizeof(idt) - 1;
    pointer.base = (uint32_t)(uintptr_t)idt;
    __asm__ volatile ("lidt %0" : : "m"(pointer));

    pic_remap();
    divisor = PIT_INPUT_HZ / frequency_hz;
    outb(PIT_COMMAND, 0x36);
    outb(PIT_CHANNEL0, (uint8_t)(divisor & 0xFFU));
    outb(PIT_CHANNEL0, (uint8_t)((divisor >> 8) & 0xFFU));
    irq_restore(flags);
    return 0;
}

void timer_interrupt_handler(void) {
    outb(PIC1_COMMAND, 0x20);
    scheduler_tick();
}
