#include <zerox/paging.h>
#include <zerox/kprintf.h>

static int nx_enabled;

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

static inline void write_efer(uint64_t value)
{
    uint32_t lo = (uint32_t)value;
    uint32_t hi = (uint32_t)(value >> 32);
    __asm__ volatile("wrmsr" : : "a"(lo), "d"(hi), "c"(0xC0000080u));
}

static int cpu_has_nx(void)
{
    uint32_t max_ext, eax, ebx, ecx, edx;
    __asm__ volatile("cpuid"
                     : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     : "a"(0x80000000u));
    max_ext = eax;
    if (max_ext < 0x80000001u) {
        return 0;
    }
    __asm__ volatile("cpuid"
                     : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     : "a"(0x80000001u));
    return (edx & (1u << 20)) != 0;
}

void paging_init(void)
{
    uint64_t cr0 = read_cr0();
    uint64_t cr3 = read_cr3();
    uint64_t efer = read_efer();

    /* Enable the no-execute bit if the CPU supports it; vmm_map() masks NX
     * flags when it is unavailable. */
    if ((efer & (1ULL << 11)) == 0 && cpu_has_nx()) {
        write_efer(efer | (1ULL << 11));
        efer = read_efer();
    }
    nx_enabled = (efer & (1ULL << 11)) != 0;

    kprintf("[mem] paging: 4-level x86_64, identity 1 GiB (2 MiB pages), "
            "cr3=0x%016lx PG=%lu LME=%lu LMA=%lu NX=%lu\n",
            cr3, (cr0 >> 31) & 1u, (efer >> 8) & 1u, (efer >> 10) & 1u,
            (efer >> 11) & 1u);
}

int paging_nx_enabled(void)
{
    return nx_enabled;
}
