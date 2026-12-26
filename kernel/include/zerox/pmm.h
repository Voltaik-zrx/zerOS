#ifndef ZEROX_PMM_H
#define ZEROX_PMM_H

#include <zerox/types.h>
#include <zerox/multiboot.h>

#define PMM_PAGE_SIZE  4096UL
#define PMM_MAX_MEMORY (512UL * 1024UL * 1024UL)

struct pmm_stats {
    uint32_t total_pages;   /* usable pages found in the memory map */
    uint32_t free_pages;
    uint32_t used_pages;
    uint64_t total_bytes;   /* raw usable memory advertised by bootloader */
    uint64_t usable_bytes;  /* usable bytes tracked by the bitmap (<= 512 MiB) */
};

void pmm_init(uint32_t magic, struct multiboot_info *mbi);
uint64_t pmm_alloc_page(void);
void pmm_free_page(uint64_t phys);
uint64_t pmm_alloc_contiguous(uint32_t pages);
uint64_t pmm_alloc_contiguous_aligned(uint32_t pages, uint32_t align_pages);
void pmm_reserve_range(uint64_t start, uint64_t end);
struct pmm_stats pmm_get_stats(void);

#endif
