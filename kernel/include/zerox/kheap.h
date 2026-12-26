#ifndef ZEROX_KHEAP_H
#define ZEROX_KHEAP_H

#include <zerox/types.h>

struct kheap_stats {
    uint64_t start;
    uint64_t size;
    uint64_t used_bytes;
    uint64_t free_bytes;
    uint32_t total_blocks;
    uint32_t free_blocks;
};

void kheap_init(void);
void *kmalloc(size_t size);
void *kzalloc(size_t size);
void kfree(void *ptr);
struct kheap_stats kheap_get_stats(void);

#endif
