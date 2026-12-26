#include <zerox/paging.h>
#include <zerox/kprintf.h>

extern uint8_t boot_pml4[];

static inline uint64_t read_cr0(void)
{
    uint64_t v;
    __asm__ volatile("mov %%cr0, %0" : "=r"(v));
    return v;
}

static inline uint64_t read_cr3(void)
{
    uint64_t v;
    __asm__ volatile("mov %%cr3, %0" : "=r"(v));
    return v;
}

static inline uint64_t read_efer(void)
{
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080u));
    return ((uint64_t)hi << 32) | lo;
}

void paging_init(void)
{
    uint64_t cr0 = read_cr0();
    uint64_t cr3 = read_cr3();
    uint64_t efer = read_efer();

    kprintf("[mem] paging: 4-level x86_64, identity 1 GiB (2 MiB pages), "
            "cr3=0x%016lx PG=%lu LME=%lu LMA=%lu\n",
            cr3, (cr0 >> 31) & 1u, (efer >> 8) & 1u, (efer >> 10) & 1u);
}
