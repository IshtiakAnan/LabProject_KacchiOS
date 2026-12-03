#include "memory.h"
#include "interrupts.h"

#define MULTIBOOT_BOOTLOADER_MAGIC 0x2BADB002
#define MULTIBOOT_INFO_MEMORY     0x00000001
#define HEAP_ALIGNMENT            16U
#define MIN_HEAP_SIZE             (64U * 1024U)
#define BLOCK_MAGIC               0x4B4D454DU

typedef struct {
    uint32_t flags;
    uint32_t mem_lower;
    uint32_t mem_upper;
} multiboot_info_t;

typedef struct memory_block {
    uint32_t size;
    uint32_t magic;
    uint32_t is_free;
    struct memory_block *next;
} memory_block_t;

extern uint8_t __kernel_end;

static memory_block_t *heap_first;
static uintptr_t heap_start;
static uintptr_t heap_end;

static uintptr_t align_up(uintptr_t value) {
    return (value + HEAP_ALIGNMENT - 1U) & ~(HEAP_ALIGNMENT - 1U);
}

static uint32_t align_size(size_t size) {
    if (size > 0xFFFFFFFFU - (HEAP_ALIGNMENT - 1U)) {
        return 0;
    }
    return (size + HEAP_ALIGNMENT - 1U) & ~(HEAP_ALIGNMENT - 1U);
}

int memory_init(uint32_t info_ptr, uint32_t magic) {
    multiboot_info_t *info;
    uint32_t memory_end;
    uint32_t upper_bytes;
    uint32_t kernel_end = (uint32_t)(uintptr_t)&__kernel_end;
    uintptr_t aligned_end;

    heap_first = NULL;
    heap_start = 0;
    heap_end = 0;

    if (magic != MULTIBOOT_BOOTLOADER_MAGIC) {
        return -1;
    }
    if (info_ptr == 0) {
        return -2;
    }

    info = (multiboot_info_t *)(uintptr_t)info_ptr;
    if ((info->flags & MULTIBOOT_INFO_MEMORY) == 0) {
        return -3;
    }
    if (info->mem_upper > (0xFFFFFFFFU - 0x00100000U) / 1024U) {
        return -4;
    }

    upper_bytes = info->mem_upper * 1024U;
    memory_end = 0x00100000U + upper_bytes;
    aligned_end = align_up(kernel_end);

    if (memory_end <= aligned_end ||
        memory_end - aligned_end < MIN_HEAP_SIZE) {
        return -5;
    }

    heap_start = aligned_end;
    heap_end = memory_end & ~(HEAP_ALIGNMENT - 1U);
    heap_first = (memory_block_t *)heap_start;
    heap_first->size = (uint32_t)(heap_end - heap_start -
                                  sizeof(memory_block_t));
    heap_first->magic = BLOCK_MAGIC;
    heap_first->is_free = 1;
    heap_first->next = NULL;
    return 0;
}

void *kmalloc(size_t requested_size) {
    memory_block_t *block;
    uint32_t size = align_size(requested_size);
    uint32_t flags;

    if (size == 0) {
        return NULL;
    }

    flags = irq_save();
    for (block = heap_first; block != NULL; block = block->next) {
        if (block->magic != BLOCK_MAGIC) {
            irq_restore(flags);
            return NULL;
        }
        if (block->is_free && block->size >= size) {
            uint32_t remainder = block->size - size;

            if (remainder >= sizeof(memory_block_t) + HEAP_ALIGNMENT) {
                memory_block_t *split =
                    (memory_block_t *)((uintptr_t)(block + 1) + size);
                split->size = remainder - sizeof(memory_block_t);
                split->magic = BLOCK_MAGIC;
                split->is_free = 1;
                split->next = block->next;
                block->next = split;
                block->size = size;
            }
            block->is_free = 0;
            irq_restore(flags);
            return block + 1;
        }
    }

    irq_restore(flags);
    return NULL;
}

int kfree(void *ptr) {
    memory_block_t *block;
    memory_block_t *previous = NULL;
    uint32_t flags;

    if (ptr == NULL) {
        return 0;
    }

    if ((uintptr_t)ptr < heap_start + sizeof(memory_block_t) ||
        (uintptr_t)ptr >= heap_end ||
        ((uintptr_t)ptr & (HEAP_ALIGNMENT - 1U)) != 0) {
        return -1;
    }

    flags = irq_save();
    for (block = heap_first; block != NULL; block = block->next) {
        if ((void *)(block + 1) == ptr) {
            break;
        }
        previous = block;
    }

    if (block == NULL || block->magic != BLOCK_MAGIC || block->is_free) {
        irq_restore(flags);
        return -1;
    }

    block->is_free = 1;
    if (block->next != NULL && block->next->magic == BLOCK_MAGIC &&
        block->next->is_free &&
        (uintptr_t)(block + 1) + block->size == (uintptr_t)block->next) {
        block->size += sizeof(memory_block_t) + block->next->size;
        block->next = block->next->next;
    }

    if (previous != NULL && previous->magic == BLOCK_MAGIC &&
        previous->is_free &&
        (uintptr_t)(previous + 1) + previous->size == (uintptr_t)block) {
        previous->size += sizeof(memory_block_t) + block->size;
        previous->next = block->next;
    }

    irq_restore(flags);
    return 0;
}

size_t memory_available(void) {
    memory_block_t *block;
    size_t available = 0;
    uint32_t flags = irq_save();

    for (block = heap_first; block != NULL; block = block->next) {
        if (block->magic != BLOCK_MAGIC) {
            break;
        }
        if (block->is_free) {
            available += block->size;
        }
    }

    irq_restore(flags);
    return available;
}
