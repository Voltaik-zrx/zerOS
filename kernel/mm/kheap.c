#include <zerox/kheap.h>
#include <zerox/pmm.h>
#include <zerox/vmm.h>
#include <zerox/kprintf.h>
#include <zerox/string.h>

#define HEAP_MAGIC 0x5A45524F48454150ULL /* "ZEROHEAP" */

/* The heap lives in a dedicated high-half virtual window and grows by
 * mapping fresh 4 KiB pages from the PMM. A kernel heap pointer is no longer
 * a physical address, but the window is mapped contiguously so the existing
 * block allocator can keep using simple virtual pointer arithmetic. */
#define HEAP_VIRT_BASE  0xFFFFB00000000000ULL
#define HEAP_INITIAL_PAGES 16u               /* 64 KiB at boot */
#define HEAP_GROW_BYTES (32ULL * 1024ULL)    /* grow in 32 KiB steps */
#define HEAP_MAX_SIZE   (64ULL * 1024ULL * 1024ULL)
#define HEAP_PAGE_FLAGS (VMM_KERNEL_RW | VMM_PAGE_NX)

struct block {
    uint64_t size;   /* payload bytes, excluding this header */
    uint64_t free;
    struct block *next;
    uint64_t magic;
};

static struct block *head;
static uint64_t heap_start;
static uint64_t heap_size;

static void unmap_heap_range(uint64_t virt, uint32_t pages)
{
    for (uint32_t i = 0; i < pages; i++) {
        uint64_t v = virt + (uint64_t)i * VMM_PAGE_SIZE;
        uint64_t phys = 0;
        if (vmm_lookup(v, &phys, NULL) == VMM_OK) {
            (void)vmm_unmap(v);
            if (phys != 0) {
                pmm_free_page(phys);
            }
        }
    }
}

static int map_heap_range(uint64_t virt, uint32_t pages)
{
    uint32_t mapped = 0;
    for (; mapped < pages; mapped++) {
        uint64_t phys = pmm_alloc_page();
        if (phys == 0) {
            break;
        }
        memset((void *)(uintptr_t)phys, 0, VMM_PAGE_SIZE);
        if (vmm_map(virt + (uint64_t)mapped * VMM_PAGE_SIZE, phys,
                    HEAP_PAGE_FLAGS) != VMM_OK) {
            pmm_free_page(phys);
            break;
        }
    }
    if (mapped != pages) {
        unmap_heap_range(virt, mapped);
        return -1;
    }
    return 0;
}

void kheap_init(void)
{
    uint64_t initial = (uint64_t)HEAP_INITIAL_PAGES * VMM_PAGE_SIZE;
    if (initial > HEAP_MAX_SIZE) {
        kpanic("kheap: initial size exceeds maximum");
    }
    if (map_heap_range(HEAP_VIRT_BASE, HEAP_INITIAL_PAGES) != 0) {
        kpanic("kheap: unable to map initial heap pages");
    }

    heap_start = HEAP_VIRT_BASE;
    heap_size = initial;

    head = (struct block *)(uintptr_t)heap_start;
    head->size = heap_size - sizeof(struct block);
    head->free = 1;
    head->next = NULL;
    head->magic = HEAP_MAGIC;

    kprintf("[mem] heap: 0x%016lx..0x%016lx (initial %lu KiB, growable to %lu MiB)\n",
            heap_start, heap_start + heap_size, heap_size >> 10,
            (uint64_t)(HEAP_MAX_SIZE >> 20));
}

static int kheap_grow(size_t need)
{
    if (heap_size >= HEAP_MAX_SIZE) {
        return 0;
    }

    uint64_t wanted = (uint64_t)need + sizeof(struct block);
    if (wanted < HEAP_GROW_BYTES) {
        wanted = HEAP_GROW_BYTES;
    }
    uint64_t available = HEAP_MAX_SIZE - heap_size;
    if (wanted > available) {
        wanted = available;
    }
    uint64_t added = ALIGN_DOWN(wanted, VMM_PAGE_SIZE);
    if (added != wanted) {
        added = ALIGN_UP(wanted, VMM_PAGE_SIZE);
        if (added > available) {
            added = ALIGN_DOWN(available, VMM_PAGE_SIZE);
        }
    }
    if (added == 0 || added - sizeof(struct block) < need) {
        return 0;
    }

    uint64_t old_size = heap_size;
    uint64_t old_end = heap_start + old_size;
    uint32_t pages = (uint32_t)(added / VMM_PAGE_SIZE);
    if (map_heap_range(old_end, pages) != 0) {
        return 0;
    }

    struct block *last = head;
    while (last->next != NULL) {
        last = last->next;
    }
    uint8_t *last_end = (uint8_t *)last + sizeof(struct block) + last->size;
    if (last->free && last_end == (uint8_t *)(uintptr_t)old_end) {
        last->size += added;
    } else {
        struct block *nb = (struct block *)(uintptr_t)old_end;
        nb->size = added - sizeof(struct block);
        nb->free = 1;
        nb->next = NULL;
        nb->magic = HEAP_MAGIC;
        last->next = nb;
    }
    heap_size += added;
    return 1;
}

void *kmalloc(size_t size)
{
    if (size == 0) {
        size = 1;
    }
    if (size > HEAP_MAX_SIZE) {
        return NULL;
    }
    uint64_t need = ALIGN_UP((uint64_t)size, 16);
    if (need + sizeof(struct block) > HEAP_MAX_SIZE) {
        return NULL;
    }

    for (;;) {
        for (struct block *b = head; b != NULL; b = b->next) {
            if (!b->free || b->magic != HEAP_MAGIC || b->size < need) {
                continue;
            }
            if (b->size >= need + sizeof(struct block) + 16) {
                struct block *nb =
                    (struct block *)((uint8_t *)b + sizeof(struct block) + need);
                nb->size = b->size - need - sizeof(struct block);
                nb->free = 1;
                nb->next = b->next;
                nb->magic = HEAP_MAGIC;
                b->size = need;
                b->next = nb;
            }
            b->free = 0;
            return (uint8_t *)b + sizeof(struct block);
        }
        if (!kheap_grow((size_t)need)) {
            return NULL;
        }
    }
}

void *kzalloc(size_t size)
{
    void *p = kmalloc(size);
    if (p != NULL) {
        memset(p, 0, size);
    }
    return p;
}

void kfree(void *ptr)
{
    if (ptr == NULL) {
        return;
    }

    uint64_t addr = (uint64_t)(uintptr_t)ptr;
    if (addr < heap_start + sizeof(struct block) ||
        addr >= heap_start + heap_size) {
        kprintf("[heap] invalid kfree(%p)\n", ptr);
        return;
    }

    struct block *b = (struct block *)(uintptr_t)(addr - sizeof(struct block));
    if (b->magic != HEAP_MAGIC) {
        kprintf("[heap] kfree(%p): corrupt block header\n", ptr);
        return;
    }
    if (b->free) {
        kprintf("[heap] double kfree(%p)\n", ptr);
        return;
    }
    b->free = 1;

    /* Merge with the previous block if it is free. */
    struct block *prev = NULL;
    for (struct block *cur = head; cur != NULL && cur != b; cur = cur->next) {
        prev = cur;
    }
    if (prev != NULL && prev->free) {
        prev->size += sizeof(struct block) + b->size;
        prev->next = b->next;
        b = prev;
    }

    /* Merge forward while the next block is free. */
    while (b->next != NULL && b->next->free && b->next->magic == HEAP_MAGIC) {
        struct block *n = b->next;
        b->size += sizeof(struct block) + n->size;
        b->next = n->next;
    }
}

struct kheap_stats kheap_get_stats(void)
{
    struct kheap_stats s;
    s.start = heap_start;
    s.size = heap_size;
    s.used_bytes = 0;
    s.free_bytes = 0;
    s.total_blocks = 0;
    s.free_blocks = 0;

    for (struct block *b = head; b != NULL; b = b->next) {
        s.total_blocks++;
        if (b->free) {
            s.free_blocks++;
            s.free_bytes += b->size;
        } else {
            s.used_bytes += b->size;
        }
    }
    return s;
}
