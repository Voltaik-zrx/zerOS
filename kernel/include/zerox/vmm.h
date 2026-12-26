#ifndef ZEROX_VMM_H
#define ZEROX_VMM_H

#include <zerox/types.h>

#define VMM_PAGE_SIZE 4096UL

/* Hardware page-table flags (the low 12 bits plus NX). */
#define VMM_PAGE_PRESENT  (1ULL << 0)
#define VMM_PAGE_WRITE    (1ULL << 1)
#define VMM_PAGE_USER     (1ULL << 2)
#define VMM_PAGE_PWT      (1ULL << 3)
#define VMM_PAGE_PCD      (1ULL << 4)
#define VMM_PAGE_ACCESSED (1ULL << 5)
#define VMM_PAGE_DIRTY    (1ULL << 6)
#define VMM_PAGE_HUGE     (1ULL << 7)
#define VMM_PAGE_GLOBAL   (1ULL << 8)
#define VMM_PAGE_NX       (1ULL << 63)

#define VMM_ADDR_MASK     0x000FFFFFFFFFF000ULL
#define VMM_FLAGS_MASK    (VMM_PAGE_PRESENT | VMM_PAGE_WRITE | VMM_PAGE_USER | \
                           VMM_PAGE_PWT | VMM_PAGE_PCD | VMM_PAGE_ACCESSED | \
                           VMM_PAGE_DIRTY | VMM_PAGE_HUGE | VMM_PAGE_GLOBAL | \
                           VMM_PAGE_NX)

/* Commonly used permission combinations (PRESENT is added by vmm_map). */
#define VMM_KERNEL_RO 0ULL
#define VMM_KERNEL_RW VMM_PAGE_WRITE
#define VMM_USER_RO   VMM_PAGE_USER
#define VMM_USER_RW   (VMM_PAGE_USER | VMM_PAGE_WRITE)

#define VMM_OK            0
#define VMM_ERR_INVALID  (-1)
#define VMM_ERR_NOMEM    (-2)
#define VMM_ERR_MAPPED   (-3)
#define VMM_ERR_UNMAPPED (-4)

struct vmm_stats {
    uint64_t pml4_phys;     /* active page-map level 4 physical address */
    uint64_t table_pages;   /* dynamic page-table pages owned by VMM */
    uint64_t mapped_pages;  /* 4 KiB-equivalent leaf mappings across VMM */
};

void vmm_init(void);

/* Address spaces: each user AS has a private PML4 with shared kernel slots
 * (low identity map slot 0 and upper-half slots 256..511). User slots are
 * 1..255, i.e. virtual addresses 0x0000008000000000..0x00007FFFFFFFF000. */
uint64_t vmm_kernel_pml4(void);
uint64_t vmm_current_pml4(void);
uint64_t vmm_create_as(void);
uint64_t vmm_clone_as(uint64_t src_pml4);
void vmm_destroy_as(uint64_t pml4_phys);
int vmm_switch_as(uint64_t pml4_phys);

int vmm_map_as(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags);
int vmm_map_2m_as(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags);
int vmm_unmap_as(uint64_t pml4_phys, uint64_t virt);
int vmm_protect_as(uint64_t pml4_phys, uint64_t virt, uint64_t flags);
int vmm_lookup_as(uint64_t pml4_phys, uint64_t virt, uint64_t *phys, uint64_t *flags);
int vmm_map_range_as(uint64_t pml4_phys, uint64_t virt, uint64_t phys,
                     size_t pages, uint64_t flags);
int vmm_unmap_range_as(uint64_t pml4_phys, uint64_t virt, size_t pages);

/* Map/unmap one 4 KiB page in the active address space. `phys` and `virt`
 * must be 4 KiB aligned and `virt` canonical. `flags` are permission/attribute
 * bits (PRESENT is implied); VMM_PAGE_NX is dropped if the CPU lacks NX. */
int vmm_map(uint64_t virt, uint64_t phys, uint64_t flags);
/* Install one 2 MiB huge page; both addresses must be 2 MiB aligned. */
int vmm_map_2m(uint64_t virt, uint64_t phys, uint64_t flags);
int vmm_unmap(uint64_t virt);
int vmm_protect(uint64_t virt, uint64_t flags);

/* Translate a virtual address, also reporting huge pages from the boot map. */
int vmm_lookup(uint64_t virt, uint64_t *phys, uint64_t *flags);

/* Range helpers; vmm_map_range rolls back already-installed pages on error. */
int vmm_map_range(uint64_t virt, uint64_t phys, size_t pages, uint64_t flags);
int vmm_unmap_range(uint64_t virt, size_t pages);

struct vmm_stats vmm_get_stats(void);

#endif
