#include <zerox/gdt.h>
#include <zerox/string.h>

struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t base_middle;
    uint8_t access;
    uint8_t granularity;
    uint8_t base_high;
} __attribute__((packed));

/* 4 regular descriptors + 2 slots for the 16-byte TSS descriptor */
static struct gdt_entry gdt[7] __attribute__((aligned(8)));
static struct gdt_ptr gdtp;
static struct tss_entry tss;

/* Ring-0 stack used when a ring-3 task traps into the kernel. */
static uint8_t tss_stack[16384] __attribute__((aligned(16)));
/* IST1 stack for #DF so a corrupted kernel stack can still report a fault. */
static uint8_t df_stack[8192] __attribute__((aligned(16)));

extern void gdt_flush(struct gdt_ptr *ptr);
extern void tss_flush(void);

static void gdt_set_gate(int idx, uint64_t base, uint32_t limit,
                         uint8_t access, uint8_t flags)
{
    gdt[idx].limit_low   = (uint16_t)(limit & 0xFFFF);
    gdt[idx].base_low    = (uint16_t)(base & 0xFFFF);
    gdt[idx].base_middle = (uint8_t)((base >> 16) & 0xFF);
    gdt[idx].access      = access;
    gdt[idx].granularity = (uint8_t)(((limit >> 16) & 0x0F) | (flags & 0xF0));
    gdt[idx].base_high   = (uint8_t)((base >> 24) & 0xFF);
}

static void tss_install(uint64_t base, uint32_t limit)
{
    /* Entry 5 (selector 0x28) is the low half, entry 6 the high half. */
    gdt_set_gate(5, base, limit, 0x89, 0x00);
    gdt[6].limit_low   = (uint16_t)((base >> 32) & 0xFFFF);
    gdt[6].base_low    = (uint16_t)((base >> 48) & 0xFFFF);
    gdt[6].base_middle = 0;
    gdt[6].access      = 0;
    gdt[6].granularity = 0;
    gdt[6].base_high   = 0;
}

void gdt_set_kernel_stack(uint64_t rsp0)
{
    tss.rsp0 = rsp0;
}

void gdt_init(void)
{
    memset(&tss, 0, sizeof(tss));
    tss.rsp0 = (uint64_t)(tss_stack + sizeof(tss_stack));
    tss.ist[0] = (uint64_t)(df_stack + sizeof(df_stack));
    tss.iomap_base = sizeof(tss);

    gdt_set_gate(0, 0, 0, 0, 0);
    /* Flat, 4 KiB granularity, 64-bit kernel code (L=1) and data. */
    gdt_set_gate(1, 0, 0xFFFFF, 0x9A, 0xAF);
    gdt_set_gate(2, 0, 0xFFFFF, 0x92, 0xCF);
    /* User data / user 64-bit code for the ring-3 milestone. */
    gdt_set_gate(3, 0, 0xFFFFF, 0xF2, 0xCF);
    gdt_set_gate(4, 0, 0xFFFFF, 0xFA, 0xAF);
    tss_install((uint64_t)&tss, sizeof(tss) - 1);

    gdtp.limit = sizeof(gdt) - 1;
    gdtp.base = (uint64_t)&gdt;
    gdt_flush(&gdtp);
    tss_flush();
}
