#include <zerox/kheap.h>
#include <zerox/pmm.h>
#include <zerox/kprintf.h>
#include <zerox/string.h>

#define HEAP_MAGIC 0x5A45524F48454150ULL /* "ZEROHEAP" */

struct block {
    uint64_t size;   /* payload bytes, excluding this header */
    uint64_t free;
    struct block *next;
    uint64_t magic;
};

static struct block *head;
static uint64_t heap_start;
static uint64_t heap_size;

void kheap_init(void)
{
    struct pmm_stats ps = pmm_get_stats();

    uint32_t want = ps.free_pages / 4;
    if (want > 4096) {
        want = 4096; /* cap the boot heap at 16 MiB */
    }
    if (want < 64) {
        want = ps.free_pages < 64 ? ps.free_pages : 64;
    }

    uint64_t base = 0;
    uint32_t got = 0;
    while (want >= 16) {
        base = pmm_alloc_contiguous(want);
        if (base != 0) {
            got = want;
            break;
        }
        want /= 2;
    }
    if (got == 0) {
        kpanic("kheap: unable to allocate contiguous pages");
    }

    heap_start = base;
    heap_size = (uint64_t)got * PMM_PAGE_SIZE;

    head = (struct block *)(uintptr_t)heap_start;
    head->size = heap_size - sizeof(struct block);
    head->free = 1;
    head->next = NULL;
    head->magic = HEAP_MAGIC;

    kprintf("[mem] heap: 0x%016lx..0x%016lx (%lu KiB, %u pages)\n",
            heap_start, heap_start + heap_size, heap_size >> 10, got);
}

void *kmalloc(size_t size)
{
    if (size == 0) {
        size = 1;
    }
    uint64_t need = ALIGN_UP((uint64_t)size, 16);
    if (head == NULL || need + sizeof(struct block) > heap_size) {
        return NULL;
    }

    for (struct block *b = head; b != NULL; b = b->next) {
        if (!b->free || b->size < need) {
            continue;
        }
        if (b->size >= need + sizeof(struct block) + 16) {
            struct block *nb = (struct block *)((uint8_t *)b + sizeof(struct block) + need);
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
    return NULL;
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
    if (addr < heap_start + sizeof(struct block) || addr >= heap_start + heap_size) {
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
