#include <zerox/pmm.h>
#include <zerox/kprintf.h>
#include <zerox/string.h>

#define PMM_MAX_PAGES ((uint32_t)(PMM_MAX_MEMORY / PMM_PAGE_SIZE))

/* One bit per 4 KiB page; 1 = used/reserved, 0 = free. */
static uint32_t bitmap[PMM_MAX_PAGES / 32];
static uint32_t allocated_bitmap[PMM_MAX_PAGES / 32];
static uint32_t free_pages;
static uint32_t total_pages;
static uint64_t raw_usable_bytes;

extern uint8_t _kernel_start[];
extern uint8_t _kernel_end[];

static int page_is_used(uint32_t page)
{
    return (bitmap[page >> 5] & (1u << (page & 31))) != 0;
}

static void page_set_used(uint32_t page)
{
    bitmap[page >> 5] |= (1u << (page & 31));
}

static void page_set_free(uint32_t page)
{
    bitmap[page >> 5] &= ~(1u << (page & 31));
    allocated_bitmap[page >> 5] &= ~(1u << (page & 31));
}

static int page_is_allocated(uint32_t page)
{
    return (allocated_bitmap[page >> 5] & (1u << (page & 31))) != 0;
}

static void page_set_allocated(uint32_t page)
{
    allocated_bitmap[page >> 5] |= (1u << (page & 31));
}

static void mark_usable_region(uint64_t base, uint64_t length)
{
    if (length == 0) {
        return;
    }
    if (length > ~0ULL - base) {
        return;
    }
    if (length > ~0ULL - raw_usable_bytes) {
        raw_usable_bytes = ~0ULL;
    } else {
        raw_usable_bytes += length;
    }

    if (base >= PMM_MAX_MEMORY) {
        return;
    }
    uint64_t end = base + length;
    if (end > PMM_MAX_MEMORY) {
        end = PMM_MAX_MEMORY;
    }

    uint64_t first = (base + PMM_PAGE_SIZE - 1) >> 12;
    uint64_t last = end >> 12;
    for (uint64_t p = first; p < last; p++) {
        uint32_t page = (uint32_t)p;
        if (page_is_used(page)) {
            page_set_free(page);
            free_pages++;
            total_pages++;
        }
    }
}

void pmm_init(uint32_t magic, struct multiboot_info *mbi)
{
    if (magic != MULTIBOOT_BOOTLOADER_MAGIC) {
        kpanic("pmm: bad multiboot magic 0x%08x", magic);
    }
    if (mbi == NULL) {
        kpanic("pmm: null multiboot info");
    }

    memset(bitmap, 0xFF, sizeof(bitmap));
    memset(allocated_bitmap, 0, sizeof(allocated_bitmap));
    free_pages = 0;
    total_pages = 0;
    raw_usable_bytes = 0;

    if (mbi->flags & MULTIBOOT_INFO_MMAP) {
        uint32_t offset = 0;
        if ((uint64_t)mbi->mmap_addr + mbi->mmap_length > 0x40000000ULL) {
            kpanic("pmm: multiboot memory map is outside identity map");
        }
        while (offset < mbi->mmap_length) {
            uint32_t remaining = mbi->mmap_length - offset;
            if (remaining < sizeof(uint32_t)) {
                kpanic("pmm: truncated multiboot memory-map header");
            }
            struct multiboot_mmap_entry *e =
                (struct multiboot_mmap_entry *)(uintptr_t)
                    ((uint64_t)mbi->mmap_addr + offset);
            uint32_t step = e->size + sizeof(e->size);
            if (e->size < sizeof(*e) - sizeof(e->size) ||
                step < sizeof(*e) || step > remaining) {
                kpanic("pmm: invalid multiboot memory-map entry size");
            }
            if (e->type == 1) {
                uint64_t base = ((uint64_t)e->addr_high << 32) | e->addr_low;
                uint64_t len = ((uint64_t)e->len_high << 32) | e->len_low;
                mark_usable_region(base, len);
            }
            offset += step;
        }
    } else if (mbi->flags & MULTIBOOT_INFO_MEMORY) {
        uint64_t end = 0x100000ULL + (uint64_t)mbi->mem_upper * 1024ULL;
        mark_usable_region(0x100000ULL, end - 0x100000ULL);
    } else {
        kpanic("pmm: bootloader provided no memory map");
    }

    /* Keep the first MiB (BIOS/EBDA/VGA/real-mode stubs) reserved. */
    pmm_reserve_range(0, 0x100000ULL);
    /* Reserve the kernel image, including its BSS (page tables, stacks...). */
    pmm_reserve_range((uint64_t)(uintptr_t)_kernel_start,
                      (uint64_t)(uintptr_t)_kernel_end);
}

void pmm_reserve_range(uint64_t start, uint64_t end)
{
    if (end <= start || start >= PMM_MAX_MEMORY) {
        return;
    }
    if (end > PMM_MAX_MEMORY) {
        end = PMM_MAX_MEMORY;
    }

    uint64_t first = start >> 12;
    uint64_t last = (end + PMM_PAGE_SIZE - 1) >> 12;
    if (last > PMM_MAX_PAGES) {
        last = PMM_MAX_PAGES;
    }

    for (uint64_t p = first; p < last; p++) {
        uint32_t page = (uint32_t)p;
        allocated_bitmap[page >> 5] &= ~(1u << (page & 31));
        if (!page_is_used(page)) {
            page_set_used(page);
            if (free_pages > 0) {
                free_pages--;
            }
        }
    }
}

uint64_t pmm_alloc_page(void)
{
    for (uint32_t word = 0; word < PMM_MAX_PAGES / 32; word++) {
        if (bitmap[word] == 0xFFFFFFFFu) {
            continue;
        }
        for (uint32_t bit = 0; bit < 32; bit++) {
            if ((bitmap[word] & (1u << bit)) == 0) {
                uint32_t page = word * 32 + bit;
                bitmap[word] |= (1u << bit);
                page_set_allocated(page);
                if (free_pages > 0) {
                    free_pages--;
                }
                return (uint64_t)page * PMM_PAGE_SIZE;
            }
        }
    }
    return 0;
}

void pmm_free_page(uint64_t phys)
{
    uint64_t page64 = phys >> 12;
    if (page64 >= PMM_MAX_PAGES) {
        return;
    }
    uint32_t page = (uint32_t)page64;
    if (page_is_allocated(page)) {
        page_set_free(page);
        free_pages++;
    }
}

uint64_t pmm_alloc_contiguous(uint32_t pages)
{
    if (pages == 0 || pages > free_pages) {
        return 0;
    }

    uint32_t run = 0;
    uint32_t run_start = 0;
    for (uint32_t page = 0; page < PMM_MAX_PAGES; page++) {
        if (page_is_used(page)) {
            run = 0;
            continue;
        }
        if (run == 0) {
            run_start = page;
        }
        run++;
        if (run == pages) {
            for (uint32_t i = 0; i < pages; i++) {
                page_set_used(run_start + i);
                page_set_allocated(run_start + i);
            }
            free_pages -= pages;
            return (uint64_t)run_start * PMM_PAGE_SIZE;
        }
    }
    return 0;
}

uint64_t pmm_alloc_contiguous_aligned(uint32_t pages, uint32_t align_pages)
{
    if (pages == 0 || align_pages == 0 || pages > PMM_MAX_PAGES ||
        pages > free_pages) {
        return 0;
    }

    for (uint64_t start = 0; start + pages <= PMM_MAX_PAGES;
         start += align_pages) {
        uint32_t i = 0;
        for (; i < pages; i++) {
            if (page_is_used((uint32_t)(start + i))) {
                break;
            }
        }
        if (i == pages) {
            for (uint32_t j = 0; j < pages; j++) {
                page_set_used((uint32_t)(start + j));
                page_set_allocated((uint32_t)(start + j));
            }
            free_pages -= pages;
            return start * PMM_PAGE_SIZE;
        }
    }
    return 0;
}

struct pmm_stats pmm_get_stats(void)
{
    struct pmm_stats s;
    s.total_pages = total_pages;
    s.free_pages = free_pages;
    s.used_pages = total_pages - free_pages;
    s.total_bytes = raw_usable_bytes;
    s.usable_bytes = (uint64_t)total_pages * PMM_PAGE_SIZE;
    return s;
}
