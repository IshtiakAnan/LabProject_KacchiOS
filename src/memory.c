#include "memory.h"
#include "interrupts.h"

/* Multiboot constants provided by the bootloader (GRUB / QEMU) */
#define MULTIBOOT_MAGIC       0x2BADB002U
#define MULTIBOOT_MEM_FLAG    0x00000001U
#define ONE_MB                0x00100000U

/* Heap configuration */
#define ALIGN_BYTES           16U
#define MIN_HEAP_BYTES        (64U * 1024U)
#define BLOCK_MAGIC           0x4B4D454DU /* "KMEM" - detects memory corruption */

/* Layout of the multiboot info fields we need */
typedef struct {
    uint32_t flags;
    uint32_t mem_lower; /* KB below 1 MB */
    uint32_t mem_upper; /* KB above 1 MB */
} multiboot_info_t;

/* Header placed right before every allocated or free chunk in the heap */
typedef struct heap_block {
    uint32_t data_size;       /* Usable bytes after this header */
    uint32_t magic;           /* Always BLOCK_MAGIC if the header is intact */
    uint32_t is_free;         /* 1 = free, 0 = in use */
    struct heap_block *next;  /* Next block in the linked list */
} heap_block_t;

/* Defined in link.ld: marks the first byte right after the kernel image */
extern uint8_t __kernel_end;

static heap_block_t *first_block;
static uintptr_t heap_start_addr;
static uintptr_t heap_end_addr;

/* Round an address up to the nearest 16-byte boundary */
static uintptr_t round_up_16(uintptr_t addr) {
    return (addr + ALIGN_BYTES - 1U) & ~(ALIGN_BYTES - 1U);
}

/* Round a requested byte count up to a multiple of 16, checking for 0 or overflow */
static uint32_t align_requested_size(size_t bytes_needed) {
    if (bytes_needed == 0 || bytes_needed > 0xFFFFFFFFU - (ALIGN_BYTES - 1U)) {
        return 0;
    }
    return (bytes_needed + ALIGN_BYTES - 1U) & ~(ALIGN_BYTES - 1U);
}

/* Merge `block` with `block->next` if the next block is free and directly adjacent */
static void merge_with_next(heap_block_t *block) {
    heap_block_t *next_block = block->next;
    uintptr_t block_end;

    if (next_block == NULL || next_block->magic != BLOCK_MAGIC || !next_block->is_free) {
        return;
    }

    block_end = (uintptr_t)(block + 1) + block->data_size;
    if (block_end == (uintptr_t)next_block) {
        block->data_size += sizeof(heap_block_t) + next_block->data_size;
        block->next = next_block->next;
    }
}

int memory_init(uint32_t boot_info_addr, uint32_t boot_magic) {
    multiboot_info_t *boot_info;
    uint32_t upper_bytes;
    uint32_t ram_end;
    uint32_t kernel_end_addr = (uint32_t)(uintptr_t)&__kernel_end;
    uintptr_t aligned_kernel_end;

    first_block = NULL;
    heap_start_addr = 0;
    heap_end_addr = 0;

    if (boot_magic != MULTIBOOT_MAGIC) {
        return -1;
    }
    if (boot_info_addr == 0) {
        return -2;
    }

    boot_info = (multiboot_info_t *)(uintptr_t)boot_info_addr;
    if ((boot_info->flags & MULTIBOOT_MEM_FLAG) == 0) {
        return -3;
    }
    if (boot_info->mem_upper > (0xFFFFFFFFU - ONE_MB) / 1024U) {
        return -4;
    }

    upper_bytes = boot_info->mem_upper * 1024U;
    ram_end = ONE_MB + upper_bytes;
    aligned_kernel_end = round_up_16(kernel_end_addr);

    if (ram_end <= aligned_kernel_end ||
        ram_end - aligned_kernel_end < MIN_HEAP_BYTES) {
        return -5;
    }

    /* Start the heap right after the kernel and end it at the 16-byte aligned RAM limit */
    heap_start_addr = aligned_kernel_end;
    heap_end_addr = ram_end & ~(ALIGN_BYTES - 1U);

    /* Create one big free block covering the entire heap */
    first_block = (heap_block_t *)heap_start_addr;
    first_block->data_size = (uint32_t)(heap_end_addr - heap_start_addr - sizeof(heap_block_t));
    first_block->magic = BLOCK_MAGIC;
    first_block->is_free = 1;
    first_block->next = NULL;
    return 0;
}

void *kmalloc(size_t bytes_needed) {
    heap_block_t *current;
    uint32_t needed_size = align_requested_size(bytes_needed);
    uint32_t irq_flags;

    if (needed_size == 0) {
        return NULL;
    }

    /* Disable interrupts while modifying the heap list */
    irq_flags = irq_save();

    /* First-Fit: find the first free block that is large enough */
    for (current = first_block; current != NULL; current = current->next) {
        if (current->magic != BLOCK_MAGIC) {
            irq_restore(irq_flags);
            return NULL;
        }

        if (current->is_free && current->data_size >= needed_size) {
            uint32_t leftover = current->data_size - needed_size;

            /* Split the block if the leftover space can hold a header + at least 16 bytes */
            if (leftover >= sizeof(heap_block_t) + ALIGN_BYTES) {
                heap_block_t *new_free_block =
                    (heap_block_t *)((uintptr_t)(current + 1) + needed_size);

                new_free_block->data_size = leftover - sizeof(heap_block_t);
                new_free_block->magic = BLOCK_MAGIC;
                new_free_block->is_free = 1;
                new_free_block->next = current->next;

                current->next = new_free_block;
                current->data_size = needed_size;
            }

            current->is_free = 0;
            irq_restore(irq_flags);
            return current + 1; /* Return pointer to usable memory right after the header */
        }
    }

    irq_restore(irq_flags);
    return NULL;
}

/* Verify an address sits inside the usable heap region and is 16-byte aligned */
static int valid_heap_address(uintptr_t addr) {
    uintptr_t min_payload = heap_start_addr + sizeof(heap_block_t);

    if (addr < min_payload || addr >= heap_end_addr) {
        return 0;
    }
    return (addr & (ALIGN_BYTES - 1U)) == 0;
}

int kfree(void *ptr) {
    heap_block_t *target;
    heap_block_t *prev_blk = NULL;
    uint32_t saved_flags;

    /* Standard C behavior: freeing NULL is a harmless no-op */
    if (ptr == NULL) {
        return 0;
    }

    if (!valid_heap_address((uintptr_t)ptr)) {
        return -1;
    }

    /* Mask timer interrupts while scanning and relinking the heap list */
    saved_flags = irq_save();

    target = first_block;
    while (target != NULL) {
        if ((void *)(target + 1) == ptr) {
            break;
        }
        prev_blk = target;
        target = target->next;
    }

    /* Reject pointers not matching an active, intact, allocated block */
    if (target == NULL || target->magic != BLOCK_MAGIC || target->is_free) {
        irq_restore(saved_flags);
        return -1;
    }

    target->is_free = 1;

    /* Merge right first so a left merge absorbs the combined chunk at once */
    merge_with_next(target);
    if (prev_blk != NULL && prev_blk->magic == BLOCK_MAGIC && prev_blk->is_free) {
        merge_with_next(prev_blk);
    }

    irq_restore(saved_flags);
    return 0;
}

size_t memory_available(void) {
    heap_block_t *blk;
    size_t total_free = 0;
    uint32_t saved_flags = irq_save();

    for (blk = first_block; blk != NULL; blk = blk->next) {
        if (blk->magic != BLOCK_MAGIC) {
            break;
        }
        if (blk->is_free) {
            total_free += blk->data_size;
        }
    }

    irq_restore(saved_flags);
    return total_free;
}

int memory_get_stats(memory_stats_t *stats) {
    heap_block_t *blk;
    uint32_t saved_flags;

    if (stats == NULL || first_block == NULL) {
        return -1;
    }

    stats->total_bytes = (size_t)(heap_end_addr - heap_start_addr);
    stats->used_bytes = 0;
    stats->free_bytes = 0;
    stats->total_blocks = 0;
    stats->free_blocks = 0;

    saved_flags = irq_save();
    for (blk = first_block; blk != NULL; blk = blk->next) {
        if (blk->magic != BLOCK_MAGIC) {
            irq_restore(saved_flags);
            return -1;
        }
        stats->total_blocks++;
        if (blk->is_free) {
            stats->free_bytes += blk->data_size;
            stats->free_blocks++;
        } else {
            stats->used_bytes += blk->data_size;
        }
    }

    irq_restore(saved_flags);
    return 0;
}
