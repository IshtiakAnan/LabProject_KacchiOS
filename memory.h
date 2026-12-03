#ifndef MEMORY_H
#define MEMORY_H

#include "types.h"

int memory_init(uint32_t multiboot_info_ptr, uint32_t multiboot_magic);
void *kmalloc(size_t size);
int kfree(void *ptr);
size_t memory_available(void);

#endif
