#ifndef MEMORY_H
#define MEMORY_H

#include "types.h"

/* Heap summary statistics for diagnostics */
typedef struct {
    size_t total_bytes;
    size_t used_bytes;
    size_t free_bytes;
    uint32_t total_blocks;
    uint32_t free_blocks;
} memory_stats_t;

/* Set up the kernel heap using memory info from the bootloader. Returns 0 on success. */
int memory_init(uint32_t boot_info_addr, uint32_t boot_magic);

/* Allocate at least `bytes_needed` bytes from the heap (returns NULL if out of memory). */
void *kmalloc(size_t bytes_needed);

/* Free a previously allocated block so it can be reused (returns 0 on success, -1 on error). */
int kfree(void *ptr);

/* Return total free heap bytes currently available. */
size_t memory_available(void);

/* Collect heap utilization and block fragmentation statistics (returns 0 on success). */
int memory_get_stats(memory_stats_t *stats);

#endif
