#ifndef MEMORY_H
#define MEMORY_H

#include "types.h"

/* Set up the kernel heap using memory info from the bootloader. Returns 0 on success. */
int memory_init(uint32_t boot_info_addr, uint32_t boot_magic);

/* Allocate at least `bytes_needed` bytes from the heap (returns NULL if out of memory). */
void *kmalloc(size_t bytes_needed);

/* Free a previously allocated block so it can be reused (returns 0 on success, -1 on error). */
int kfree(void *ptr);

/* Return total free heap bytes currently available. */
size_t memory_available(void);

#endif
