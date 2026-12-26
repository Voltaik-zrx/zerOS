#ifndef ZEROX_GDT_H
#define ZEROX_GDT_H

#include <zerox/types.h>

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_USER_DATA   0x18
#define GDT_USER_CODE   0x20
#define GDT_TSS         0x28

struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

/* x86_64 TSS (104 bytes) */
struct tss_entry {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} __attribute__((packed));

void gdt_init(void);
void gdt_set_kernel_stack(uint64_t rsp0);

#endif
