/*
 * Dynamic 4 KiB virtual memory manager for the active x86_64 address space.
 *
 * The boot code installs one identity-mapped 1 GiB window using 2 MiB huge
 * pages. This module adds 4 KiB mappings anywhere in the canonical address
 * space, allocating intermediate page tables from the PMM on demand. If a
 * 1 GiB or 2 MiB huge mapping blocks a 4 KiB operation it is split into the
 * next smaller level first. Physical memory is identity mapped while Zerox
 * still runs in the lower half, so table addresses are directly dereferenced.
 */

#include <zerox/vmm.h>
#include <zerox/pmm.h>
#include <zerox/paging.h>
#include <zerox/string.h>
#include <zerox/kprintf.h>

#define PT_ENTRIES 512
#define PT_MASK    0x1FFULL

#define PML4_INDEX(v) (((v) >> 39) & PT_MASK)
#define PDPT_INDEX(v) (((v) >> 30) & PT_MASK)
#define PD_INDEX(v)   (((v) >> 21) & PT_MASK)
#define PT_INDEX(v)   (((v) >> 12) & PT_MASK)

#define VMM_2M_SIZE (2ULL * 1024ULL * 1024ULL)
#define VMM_1G_SIZE (1024ULL * 1024ULL * 1024ULL)

extern uint8_t boot_pml4[];
extern uint8_t boot_pdpt[];
extern uint8_t boot_pd[];

struct vmm_path {
    uint64_t *pml4e;
    uint64_t *pdpte;
    uint64_t *pde;
    uint64_t *pte;
    uint64_t pdpt_phys;
    uint64_t pd_phys;
    uint64_t pt_phys;
};

static uint64_t active_pml4;
static uint64_t kernel_pml4;
static struct vmm_stats stats;
static int nx_ok;

static inline void tlb_invlpg(uint64_t virt)
{
    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
}

static inline void tlb_flush_all(void)
{
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0\n\t"
                     "mov %0, %%cr3" : "=r"(cr3) : : "memory");
    (void)cr3;
}

static uint64_t *table_at(uint64_t phys)
{
    return (uint64_t *)(uintptr_t)phys;
}

static int is_canonical(uint64_t virt)
{
    uint64_t top = virt >> 47;
    return top == 0 || top == 0x1FFFFULL;
}

static uint64_t sanitize_flags(uint64_t flags)
{
    flags &= VMM_FLAGS_MASK;
    flags &= ~VMM_PAGE_HUGE;
    flags |= VMM_PAGE_PRESENT;
    if (!nx_ok) {
        flags &= ~VMM_PAGE_NX;
    }
    return flags;
}

static int is_boot_table(uint64_t phys)
{
    return phys == (uint64_t)(uintptr_t)boot_pml4 ||
           phys == (uint64_t)(uintptr_t)boot_pdpt ||
           phys == (uint64_t)(uintptr_t)boot_pd;
}

static int table_is_empty(uint64_t phys)
{
    uint64_t *t = table_at(phys);
    for (uint32_t i = 0; i < PT_ENTRIES; i++) {
        if (t[i] != 0) {
            return 0;
        }
    }
    return 1;
}

static uint64_t alloc_table(void)
{
    uint64_t phys = pmm_alloc_page();
    if (phys == 0) {
        return 0;
    }
    memset(table_at(phys), 0, VMM_PAGE_SIZE);
    stats.table_pages++;
    return phys;
}

static void release_table(uint64_t *parent_entry, uint64_t table_phys)
{
    if (is_boot_table(table_phys) || !table_is_empty(table_phys)) {
        return;
    }
    *parent_entry = 0;
    pmm_free_page(table_phys);
    if (stats.table_pages > 0) {
        stats.table_pages--;
    }
}

static int split_1g(uint64_t *pdpte)
{
    uint64_t old = *pdpte;
    if ((old & (VMM_PAGE_PRESENT | VMM_PAGE_HUGE)) !=
        (VMM_PAGE_PRESENT | VMM_PAGE_HUGE)) {
        return VMM_OK;
    }

    uint64_t pd_phys = alloc_table();
    if (pd_phys == 0) {
        return VMM_ERR_NOMEM;
    }

    uint64_t base = old & VMM_ADDR_MASK & ~(VMM_1G_SIZE - 1);
    /* Copy the 1 GiB leaf attributes (including NX/PS) to each 2 MiB huge
     * page; NX belongs on the huge leaves, not on the intermediate PD. */
    uint64_t leaf_flags = old & VMM_FLAGS_MASK;
    uint64_t *pd = table_at(pd_phys);
    for (uint32_t i = 0; i < PT_ENTRIES; i++) {
        pd[i] = (base + (uint64_t)i * VMM_2M_SIZE) |
                leaf_flags | VMM_PAGE_HUGE | VMM_PAGE_PRESENT;
    }

    *pdpte = pd_phys | VMM_PAGE_PRESENT | VMM_PAGE_WRITE |
             (old & VMM_PAGE_USER);
    stats.mapped_pages += (uint64_t)PT_ENTRIES * PT_ENTRIES;
    tlb_flush_all();
    return VMM_OK;
}

static int split_2m(uint64_t *pde)
{
    uint64_t old = *pde;
    if ((old & (VMM_PAGE_PRESENT | VMM_PAGE_HUGE)) !=
        (VMM_PAGE_PRESENT | VMM_PAGE_HUGE)) {
        return VMM_OK;
    }

    uint64_t pt_phys = alloc_table();
    if (pt_phys == 0) {
        return VMM_ERR_NOMEM;
    }

    uint64_t base = old & VMM_ADDR_MASK & ~(VMM_2M_SIZE - 1);
    uint64_t leaf_flags = old & VMM_FLAGS_MASK & ~VMM_PAGE_HUGE;
    uint64_t *pt = table_at(pt_phys);
    for (uint32_t i = 0; i < PT_ENTRIES; i++) {
        pt[i] = (base + (uint64_t)i * VMM_PAGE_SIZE) |
                leaf_flags | VMM_PAGE_PRESENT;
    }

    *pde = pt_phys | VMM_PAGE_PRESENT | VMM_PAGE_WRITE |
           (old & VMM_PAGE_USER);
    tlb_flush_all();
    return VMM_OK;
}

/* Walk to the PTE for virt. With create=0, absent intermediate entries and
 * non-present PTEs are reported with VMM_ERR_UNMAPPED. Huge mappings are
 * split when split_huge is set. */
static int walk_to_pt(uint64_t pml4_phys, uint64_t virt, int create,
                      uint64_t req_flags, int split_huge, struct vmm_path *p)
{
    int want_user = (req_flags & VMM_PAGE_USER) != 0;
    int upgraded = 0;

    memset(p, 0, sizeof(*p));
    uint64_t *pml4 = table_at(pml4_phys);

    p->pml4e = &pml4[PML4_INDEX(virt)];
    if (!(*p->pml4e & VMM_PAGE_PRESENT)) {
        if (!create) {
            return VMM_ERR_UNMAPPED;
        }
        uint64_t t = alloc_table();
        if (t == 0) {
            return VMM_ERR_NOMEM;
        }
        *p->pml4e = t | VMM_PAGE_PRESENT | VMM_PAGE_WRITE |
                    (want_user ? VMM_PAGE_USER : 0);
    } else if (want_user && !(*p->pml4e & VMM_PAGE_USER)) {
        *p->pml4e |= VMM_PAGE_USER;
        upgraded = 1;
    }
    p->pdpt_phys = *p->pml4e & VMM_ADDR_MASK;

    p->pdpte = &table_at(p->pdpt_phys)[PDPT_INDEX(virt)];
    if (!(*p->pdpte & VMM_PAGE_PRESENT)) {
        if (!create) {
            release_table(p->pml4e, p->pdpt_phys);
            return VMM_ERR_UNMAPPED;
        }
        uint64_t t = alloc_table();
        if (t == 0) {
            release_table(p->pml4e, p->pdpt_phys);
            return VMM_ERR_NOMEM;
        }
        *p->pdpte = t | VMM_PAGE_PRESENT | VMM_PAGE_WRITE |
                    (want_user ? VMM_PAGE_USER : 0);
    } else {
        if (want_user && !(*p->pdpte & VMM_PAGE_USER)) {
            *p->pdpte |= VMM_PAGE_USER;
            upgraded = 1;
        }
        if (*p->pdpte & VMM_PAGE_HUGE) {
            if (!split_huge) {
                return VMM_ERR_MAPPED;
            }
            int rc = split_1g(p->pdpte);
            if (rc != VMM_OK) {
                if (upgraded) {
                    tlb_flush_all();
                }
                return rc;
            }
            if (want_user && !(*p->pdpte & VMM_PAGE_USER)) {
                *p->pdpte |= VMM_PAGE_USER;
                upgraded = 1;
            }
        }
    }
    p->pd_phys = *p->pdpte & VMM_ADDR_MASK;

    p->pde = &table_at(p->pd_phys)[PD_INDEX(virt)];
    if (!(*p->pde & VMM_PAGE_PRESENT)) {
        if (!create) {
            release_table(p->pdpte, p->pd_phys);
            if (*p->pdpte == 0) {
                release_table(p->pml4e, p->pdpt_phys);
            }
            if (upgraded) {
                tlb_flush_all();
            }
            return VMM_ERR_UNMAPPED;
        }
        uint64_t t = alloc_table();
        if (t == 0) {
            release_table(p->pdpte, p->pd_phys);
            if (*p->pdpte == 0) {
                release_table(p->pml4e, p->pdpt_phys);
            }
            if (upgraded) {
                tlb_flush_all();
            }
            return VMM_ERR_NOMEM;
        }
        *p->pde = t | VMM_PAGE_PRESENT | VMM_PAGE_WRITE |
                  (want_user ? VMM_PAGE_USER : 0);
    } else {
        if (want_user && !(*p->pde & VMM_PAGE_USER)) {
            *p->pde |= VMM_PAGE_USER;
            upgraded = 1;
        }
        if (*p->pde & VMM_PAGE_HUGE) {
            if (!split_huge) {
                return VMM_ERR_MAPPED;
            }
            int rc = split_2m(p->pde);
            if (rc != VMM_OK) {
                if (upgraded) {
                    tlb_flush_all();
                }
                return rc;
            }
            if (want_user && !(*p->pde & VMM_PAGE_USER)) {
                *p->pde |= VMM_PAGE_USER;
                upgraded = 1;
            }
        }
    }
    p->pt_phys = *p->pde & VMM_ADDR_MASK;
    p->pte = &table_at(p->pt_phys)[PT_INDEX(virt)];

    if (upgraded) {
        tlb_flush_all();
    }
    return VMM_OK;
}

void vmm_init(void)
{
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    active_pml4 = cr3 & VMM_ADDR_MASK;
    kernel_pml4 = active_pml4;
    memset(&stats, 0, sizeof(stats));
    stats.pml4_phys = active_pml4;
    nx_ok = paging_nx_enabled();

    kprintf("[mem] vmm: dynamic 4 KiB mappings ready, pml4=0x%016lx, NX=%s\n",
            active_pml4, nx_ok ? "on" : "off");
}

int vmm_map_as(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags)
{
    if (!is_canonical(virt) || (virt & (VMM_PAGE_SIZE - 1)) != 0 ||
        (phys & (VMM_PAGE_SIZE - 1)) != 0 ||
        (phys & ~VMM_ADDR_MASK) != 0) {
        return VMM_ERR_INVALID;
    }

    uint64_t leaf_flags = sanitize_flags(flags);
    struct vmm_path p;
    int rc = walk_to_pt(pml4_phys, virt, 1, leaf_flags, 1, &p);
    if (rc != VMM_OK) {
        return rc;
    }
    if (*p.pte & VMM_PAGE_PRESENT) {
        return VMM_ERR_MAPPED;
    }

    *p.pte = (phys & VMM_ADDR_MASK) | leaf_flags;
    tlb_invlpg(virt);
    stats.mapped_pages++;
    return VMM_OK;
}

int vmm_map_2m_as(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags)
{
    if (!is_canonical(virt) ||
        (virt & (VMM_2M_SIZE - 1)) != 0 ||
        (phys & (VMM_2M_SIZE - 1)) != 0 ||
        (phys & ~VMM_ADDR_MASK) != 0) {
        return VMM_ERR_INVALID;
    }

    uint64_t leaf_flags = sanitize_flags(flags) | VMM_PAGE_HUGE;
    int want_user = (leaf_flags & VMM_PAGE_USER) != 0;
    int upgraded = 0;
    uint64_t *pml4 = table_at(pml4_phys);

    uint64_t *pml4e = &pml4[PML4_INDEX(virt)];
    if (!(*pml4e & VMM_PAGE_PRESENT)) {
        uint64_t t = alloc_table();
        if (t == 0) {
            return VMM_ERR_NOMEM;
        }
        *pml4e = t | VMM_PAGE_PRESENT | VMM_PAGE_WRITE |
                 (want_user ? VMM_PAGE_USER : 0);
    } else if (want_user && !(*pml4e & VMM_PAGE_USER)) {
        *pml4e |= VMM_PAGE_USER;
        upgraded = 1;
    }
    uint64_t pdpt_phys = *pml4e & VMM_ADDR_MASK;

    uint64_t *pdpte = &table_at(pdpt_phys)[PDPT_INDEX(virt)];
    if (!(*pdpte & VMM_PAGE_PRESENT)) {
        uint64_t t = alloc_table();
        if (t == 0) {
            release_table(pml4e, pdpt_phys);
            return VMM_ERR_NOMEM;
        }
        *pdpte = t | VMM_PAGE_PRESENT | VMM_PAGE_WRITE |
                 (want_user ? VMM_PAGE_USER : 0);
    } else {
        if (want_user && !(*pdpte & VMM_PAGE_USER)) {
            *pdpte |= VMM_PAGE_USER;
            upgraded = 1;
        }
        if (*pdpte & VMM_PAGE_HUGE) {
            int rc = split_1g(pdpte);
            if (rc != VMM_OK) {
                if (upgraded) {
                    tlb_flush_all();
                }
                return rc;
            }
            if (want_user && !(*pdpte & VMM_PAGE_USER)) {
                *pdpte |= VMM_PAGE_USER;
                upgraded = 1;
            }
        }
    }
    uint64_t pd_phys = *pdpte & VMM_ADDR_MASK;
    uint64_t *pde = &table_at(pd_phys)[PD_INDEX(virt)];
    if (upgraded) {
        tlb_flush_all();
    }
    if (*pde & VMM_PAGE_PRESENT) {
        return VMM_ERR_MAPPED;
    }

    *pde = (phys & VMM_ADDR_MASK) | leaf_flags;
    tlb_invlpg(virt);
    stats.mapped_pages += PT_ENTRIES;
    return VMM_OK;
}

int vmm_unmap_as(uint64_t pml4_phys, uint64_t virt)
{
    if (!is_canonical(virt) || (virt & (VMM_PAGE_SIZE - 1)) != 0) {
        return VMM_ERR_INVALID;
    }

    struct vmm_path p;
    int rc = walk_to_pt(pml4_phys, virt, 0, 0, 1, &p);
    if (rc != VMM_OK) {
        return rc;
    }
    if (!(*p.pte & VMM_PAGE_PRESENT)) {
        return VMM_ERR_UNMAPPED;
    }

    *p.pte = 0;
    tlb_invlpg(virt);
    if (stats.mapped_pages > 0) {
        stats.mapped_pages--;
    }

    release_table(p.pde, p.pt_phys);
    if (*p.pde == 0) {
        release_table(p.pdpte, p.pd_phys);
        if (*p.pdpte == 0) {
            release_table(p.pml4e, p.pdpt_phys);
        }
    }
    return VMM_OK;
}

int vmm_protect_as(uint64_t pml4_phys, uint64_t virt, uint64_t flags)
{
    if (!is_canonical(virt) || (virt & (VMM_PAGE_SIZE - 1)) != 0) {
        return VMM_ERR_INVALID;
    }

    uint64_t leaf_flags = sanitize_flags(flags);
    struct vmm_path p;
    int rc = walk_to_pt(pml4_phys, virt, 0, leaf_flags, 1, &p);
    if (rc != VMM_OK) {
        return rc;
    }
    if (!(*p.pte & VMM_PAGE_PRESENT)) {
        return VMM_ERR_UNMAPPED;
    }

    uint64_t old = *p.pte;
    uint64_t phys = old & VMM_ADDR_MASK;
    *p.pte = phys | leaf_flags;
    tlb_invlpg(virt);
    return VMM_OK;
}

int vmm_lookup_as(uint64_t pml4_phys, uint64_t virt, uint64_t *phys, uint64_t *flags)
{
    if (phys != NULL) {
        *phys = 0;
    }
    if (flags != NULL) {
        *flags = 0;
    }
    if (!is_canonical(virt)) {
        return VMM_ERR_INVALID;
    }

    uint64_t *pml4 = table_at(pml4_phys);
    uint64_t pml4e = pml4[PML4_INDEX(virt)];
    if (!(pml4e & VMM_PAGE_PRESENT)) {
        return VMM_ERR_UNMAPPED;
    }

    uint64_t *pdpt = table_at(pml4e & VMM_ADDR_MASK);
    uint64_t pdpte = pdpt[PDPT_INDEX(virt)];
    if (!(pdpte & VMM_PAGE_PRESENT)) {
        return VMM_ERR_UNMAPPED;
    }
    if (pdpte & VMM_PAGE_HUGE) {
        if (phys != NULL) {
            *phys = (pdpte & VMM_ADDR_MASK) + (virt & (VMM_1G_SIZE - 1));
        }
        if (flags != NULL) {
            *flags = (pdpte & VMM_FLAGS_MASK) | VMM_PAGE_HUGE;
        }
        return VMM_OK;
    }

    uint64_t *pd = table_at(pdpte & VMM_ADDR_MASK);
    uint64_t pde = pd[PD_INDEX(virt)];
    if (!(pde & VMM_PAGE_PRESENT)) {
        return VMM_ERR_UNMAPPED;
    }
    if (pde & VMM_PAGE_HUGE) {
        if (phys != NULL) {
            *phys = (pde & VMM_ADDR_MASK) + (virt & (VMM_2M_SIZE - 1));
        }
        if (flags != NULL) {
            *flags = (pde & VMM_FLAGS_MASK) | VMM_PAGE_HUGE;
        }
        return VMM_OK;
    }

    uint64_t *pt = table_at(pde & VMM_ADDR_MASK);
    uint64_t pte = pt[PT_INDEX(virt)];
    if (!(pte & VMM_PAGE_PRESENT)) {
        return VMM_ERR_UNMAPPED;
    }
    if (phys != NULL) {
        *phys = (pte & VMM_ADDR_MASK) + (virt & (VMM_PAGE_SIZE - 1));
    }
    if (flags != NULL) {
        *flags = pte & VMM_FLAGS_MASK;
    }
    return VMM_OK;
}

int vmm_map_range_as(uint64_t pml4_phys, uint64_t virt, uint64_t phys,
                     size_t pages, uint64_t flags)
{
    if (pages == 0) {
        return VMM_OK;
    }
    uint64_t last_index = (uint64_t)pages - 1;
    if (!is_canonical(virt) || (virt & (VMM_PAGE_SIZE - 1)) != 0 ||
        (phys & (VMM_PAGE_SIZE - 1)) != 0 || (phys & ~VMM_ADDR_MASK) != 0 ||
        last_index > (~0ULL - virt) / VMM_PAGE_SIZE ||
        last_index > (VMM_ADDR_MASK - phys) / VMM_PAGE_SIZE ||
        !is_canonical(virt + last_index * VMM_PAGE_SIZE) ||
        ((virt ^ (virt + last_index * VMM_PAGE_SIZE)) & (1ULL << 47))) {
        return VMM_ERR_INVALID;
    }
    for (size_t i = 0; i < pages; i++) {
        uint64_t v = virt + (uint64_t)i * VMM_PAGE_SIZE;
        uint64_t p = phys + (uint64_t)i * VMM_PAGE_SIZE;
        int rc = vmm_map_as(pml4_phys, v, p, flags);
        if (rc != VMM_OK) {
            for (size_t j = 0; j < i; j++) {
                (void)vmm_unmap_as(pml4_phys, virt + j * VMM_PAGE_SIZE);
            }
            return rc;
        }
    }
    return VMM_OK;
}

int vmm_unmap_range_as(uint64_t pml4_phys, uint64_t virt, size_t pages)
{
    if (pages == 0) {
        return VMM_OK;
    }
    uint64_t last_index = (uint64_t)pages - 1;
    if (!is_canonical(virt) || (virt & (VMM_PAGE_SIZE - 1)) != 0 ||
        last_index > (~0ULL - virt) / VMM_PAGE_SIZE ||
        !is_canonical(virt + last_index * VMM_PAGE_SIZE) ||
        ((virt ^ (virt + last_index * VMM_PAGE_SIZE)) & (1ULL << 47))) {
        return VMM_ERR_INVALID;
    }
    for (size_t i = 0; i < pages; i++) {
        int rc = vmm_unmap_as(pml4_phys,
                              virt + (uint64_t)i * VMM_PAGE_SIZE);
        if (rc != VMM_OK) {
            return rc;
        }
    }
    return VMM_OK;
}

struct vmm_stats vmm_get_stats(void)
{
    return stats;
}

/* ---- Address-space helpers ------------------------------------------- */

uint64_t vmm_kernel_pml4(void)
{
    return kernel_pml4;
}

uint64_t vmm_current_pml4(void)
{
    return active_pml4;
}

int vmm_switch_as(uint64_t pml4_phys)
{
    if (pml4_phys == 0 || (pml4_phys & (VMM_PAGE_SIZE - 1)) != 0 ||
        (pml4_phys & ~VMM_ADDR_MASK) != 0) {
        return VMM_ERR_INVALID;
    }
    active_pml4 = pml4_phys;
    stats.pml4_phys = pml4_phys;
    __asm__ volatile("mov %0, %%cr3" : : "r"(pml4_phys) : "memory");
    return VMM_OK;
}

uint64_t vmm_create_as(void)
{
    uint64_t pml4_phys = pmm_alloc_page();
    if (pml4_phys == 0) {
        return 0;
    }
    uint64_t *pml4 = table_at(pml4_phys);
    memset(pml4, 0, VMM_PAGE_SIZE);
    uint64_t *kernel = table_at(kernel_pml4);
    /* Share kernel mappings: low identity map (index 0) and all upper-half
     * kernel entries. User space owns PML4 slots 1..255. */
    for (uint32_t i = 0; i < PT_ENTRIES; i++) {
        if (i == 0 || i >= 256) {
            pml4[i] = kernel[i];
        }
    }
    stats.table_pages++;
    return pml4_phys;
}

static void free_user_pt(uint64_t pt_phys)
{
    uint64_t *pt = table_at(pt_phys);
    for (uint32_t i = 0; i < PT_ENTRIES; i++) {
        uint64_t entry = pt[i];
        if (!(entry & VMM_PAGE_PRESENT)) {
            continue;
        }
        uint64_t phys = entry & VMM_ADDR_MASK;
        if (phys != 0) {
            pmm_free_page(phys);
        }
        if (stats.mapped_pages > 0) {
            stats.mapped_pages--;
        }
    }
    pmm_free_page(pt_phys);
    if (stats.table_pages > 0) {
        stats.table_pages--;
    }
}

static void free_user_pd(uint64_t pd_phys)
{
    uint64_t *pd = table_at(pd_phys);
    for (uint32_t i = 0; i < PT_ENTRIES; i++) {
        uint64_t entry = pd[i];
        if (!(entry & VMM_PAGE_PRESENT)) {
            continue;
        }
        uint64_t phys = entry & VMM_ADDR_MASK;
        if (entry & VMM_PAGE_HUGE) {
            for (uint32_t j = 0; j < PT_ENTRIES; j++) {
                uint64_t p = phys + (uint64_t)j * VMM_PAGE_SIZE;
                if (p != 0) {
                    pmm_free_page(p);
                }
                if (stats.mapped_pages > 0) {
                    stats.mapped_pages--;
                }
            }
        } else if (phys != 0) {
            free_user_pt(phys);
        }
    }
    pmm_free_page(pd_phys);
    if (stats.table_pages > 0) {
        stats.table_pages--;
    }
}

static void free_user_pdpt(uint64_t pdpt_phys)
{
    uint64_t *pdpt = table_at(pdpt_phys);
    for (uint32_t i = 0; i < PT_ENTRIES; i++) {
        uint64_t entry = pdpt[i];
        if (!(entry & VMM_PAGE_PRESENT)) {
            continue;
        }
        uint64_t phys = entry & VMM_ADDR_MASK;
        if (entry & VMM_PAGE_HUGE) {
            /* User 1 GiB huge mappings are not created by the loader. */
            continue;
        }
        if (phys != 0) {
            free_user_pd(phys);
        }
    }
    pmm_free_page(pdpt_phys);
    if (stats.table_pages > 0) {
        stats.table_pages--;
    }
}

void vmm_destroy_as(uint64_t pml4_phys)
{
    if (pml4_phys == 0 || pml4_phys == kernel_pml4) {
        return;
    }
    uint64_t *pml4 = table_at(pml4_phys);
    /* User slots only; kernel slots 0 and 256..511 are shared. */
    for (uint32_t i = 1; i < 256; i++) {
        uint64_t entry = pml4[i];
        if (!(entry & VMM_PAGE_PRESENT)) {
            continue;
        }
        uint64_t phys = entry & VMM_ADDR_MASK;
        if (!(entry & VMM_PAGE_HUGE) && phys != 0) {
            free_user_pdpt(phys);
        }
        pml4[i] = 0;
    }
    pmm_free_page(pml4_phys);
    if (stats.table_pages > 0) {
        stats.table_pages--;
    }
}

uint64_t vmm_clone_as(uint64_t src_pml4)
{
    if (src_pml4 == 0 || (src_pml4 & (VMM_PAGE_SIZE - 1)) != 0) {
        return 0;
    }
    uint64_t dst_pml4 = vmm_create_as();
    if (dst_pml4 == 0) {
        return 0;
    }

    uint64_t *src = table_at(src_pml4);
    for (uint32_t i = 1; i < 256; i++) {
        uint64_t pml4e = src[i];
        if (!(pml4e & VMM_PAGE_PRESENT)) {
            continue;
        }
        if (pml4e & VMM_PAGE_HUGE) {
            goto fail;
        }
        uint64_t *pdpt = table_at(pml4e & VMM_ADDR_MASK);
        for (uint32_t j = 0; j < PT_ENTRIES; j++) {
            uint64_t pdpte = pdpt[j];
            if (!(pdpte & VMM_PAGE_PRESENT)) {
                continue;
            }
            if (pdpte & VMM_PAGE_HUGE) {
                goto fail;
            }
            uint64_t *pd = table_at(pdpte & VMM_ADDR_MASK);
            for (uint32_t k = 0; k < PT_ENTRIES; k++) {
                uint64_t pde = pd[k];
                if (!(pde & VMM_PAGE_PRESENT)) {
                    continue;
                }
                if (pde & VMM_PAGE_HUGE) {
                    goto fail;
                }
                uint64_t *pt = table_at(pde & VMM_ADDR_MASK);
                for (uint32_t l = 0; l < PT_ENTRIES; l++) {
                    uint64_t pte = pt[l];
                    if (!(pte & VMM_PAGE_PRESENT)) {
                        continue;
                    }
                    uint64_t virt = ((uint64_t)i << 39) |
                                    ((uint64_t)j << 30) |
                                    ((uint64_t)k << 21) |
                                    ((uint64_t)l << 12);
                    uint64_t old_phys = pte & VMM_ADDR_MASK;
                    uint64_t new_phys = pmm_alloc_page();
                    if (new_phys == 0) {
                        goto fail;
                    }
                    memcpy(table_at(new_phys), table_at(old_phys),
                           VMM_PAGE_SIZE);
                    int rc = vmm_map_as(dst_pml4, virt, new_phys,
                                        pte & VMM_FLAGS_MASK & ~VMM_PAGE_HUGE);
                    if (rc != VMM_OK) {
                        pmm_free_page(new_phys);
                        goto fail;
                    }
                }
            }
        }
    }
    return dst_pml4;

fail:
    vmm_destroy_as(dst_pml4);
    return 0;
}

/* Active-address-space wrappers (existing callers and kernel self-tests). */
int vmm_map(uint64_t virt, uint64_t phys, uint64_t flags)
{
    return vmm_map_as(active_pml4, virt, phys, flags);
}

int vmm_map_2m(uint64_t virt, uint64_t phys, uint64_t flags)
{
    return vmm_map_2m_as(active_pml4, virt, phys, flags);
}

int vmm_unmap(uint64_t virt)
{
    return vmm_unmap_as(active_pml4, virt);
}

int vmm_protect(uint64_t virt, uint64_t flags)
{
    return vmm_protect_as(active_pml4, virt, flags);
}

int vmm_lookup(uint64_t virt, uint64_t *phys, uint64_t *flags)
{
    return vmm_lookup_as(active_pml4, virt, phys, flags);
}

int vmm_map_range(uint64_t virt, uint64_t phys, size_t pages, uint64_t flags)
{
    return vmm_map_range_as(active_pml4, virt, phys, pages, flags);
}

int vmm_unmap_range(uint64_t virt, size_t pages)
{
    return vmm_unmap_range_as(active_pml4, virt, pages);
}
