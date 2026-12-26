#include <zerox/idt.h>
#include <zerox/gdt.h>
#include <zerox/pic.h>
#include <zerox/kprintf.h>
#include <zerox/string.h>
#include <zerox/vmm.h>
#include <zerox/proc.h>

static struct idt_entry idt[256];
static struct idt_ptr idtp;
static isr_handler_t irq_handlers[16];

extern uint64_t isr_stub_table[];
extern void idt_flush(struct idt_ptr *ptr);
extern void isr128(void);

static const char *exception_name(uint64_t vec)
{
    static const char *const names[32] = {
        "Divide Error", "Debug", "NMI", "Breakpoint",
        "Overflow", "BOUND Range Exceeded", "Invalid Opcode",
        "Device Not Available", "Double Fault", "Coprocessor Segment Overrun",
        "Invalid TSS", "Segment Not Present", "Stack-Segment Fault",
        "General Protection Fault", "Page Fault", "Reserved",
        "x87 Floating-Point Exception", "Alignment Check", "Machine Check",
        "SIMD Floating-Point Exception", "Virtualization Exception",
        "Control Protection Exception", "Reserved", "Reserved",
        "Reserved", "Reserved", "Reserved", "Reserved",
        "Reserved", "Reserved", "Reserved", "Reserved"
    };
    return vec < 32 ? names[vec] : "Unknown";
}

static void idt_set_gate(uint8_t vector, uint64_t base, uint16_t selector,
                         uint8_t flags, uint8_t ist)
{
    idt[vector].offset_low  = (uint16_t)(base & 0xFFFF);
    idt[vector].selector    = selector;
    idt[vector].ist         = ist & 0x7;
    idt[vector].flags       = flags;
    idt[vector].offset_mid  = (uint16_t)((base >> 16) & 0xFFFF);
    idt[vector].offset_high = (uint32_t)((base >> 32) & 0xFFFFFFFF);
    idt[vector].zero        = 0;
}

void idt_init(void)
{
    memset(idt, 0, sizeof(idt));
    memset(irq_handlers, 0, sizeof(irq_handlers));

    for (uint32_t i = 0; i < 48; i++) {
        /* Vector 8 (#DF) runs on IST1. */
        idt_set_gate((uint8_t)i, isr_stub_table[i], GDT_KERNEL_CODE, 0x8E,
                     i == 8 ? 1 : 0);
    }
    /* int 0x80 syscall gate, reachable from ring 3. */
    idt_set_gate(0x80, (uint64_t)(uintptr_t)isr128, GDT_KERNEL_CODE, 0xEE, 0);

    idtp.limit = sizeof(idt) - 1;
    idtp.base = (uint64_t)&idt;
    idt_flush(&idtp);
}

void irq_register(uint8_t irq, isr_handler_t handler)
{
    if (irq < 16) {
        irq_handlers[irq] = handler;
    }
}

void isr_handler(struct regs *r)
{
    if (r->int_no == 0x80) {
        syscall_dispatch(r);
        return;
    }

    if (r->int_no < 32) {
        if ((r->cs & 3) == 3) {
            /* Ring-3 faults terminate only the offending process. */
            proc_user_exception(r);
        }
        kprintf("\n[FAULT] %s (vector %lu), error code 0x%016lx\n",
                exception_name(r->int_no), r->int_no, r->err_code);
        if (r->int_no == 14) {
            uint64_t cr2;
            __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
            kprintf("  cr2 (faulting address) = 0x%016lx\n", cr2);
            kprintf("  page fault: %s, %s access, %s mode%s%s\n",
                    (r->err_code & 1) ? "protection violation" : "not-present page",
                    (r->err_code & 2) ? "write" : "read",
                    (r->err_code & 4) ? "user" : "kernel",
                    (r->err_code & 8) ? ", reserved bit" : "",
                    (r->err_code & 16) ? ", instruction fetch" : "");
            uint64_t phys = 0;
            uint64_t flags = 0;
            int rc = vmm_lookup(cr2, &phys, &flags);
            if (rc == VMM_OK) {
                kprintf("  mapping: phys=0x%016lx flags=0x%016lx%s\n",
                        phys, flags,
                        (flags & VMM_PAGE_HUGE) ? " (huge page)" : "");
            } else if (rc == VMM_ERR_UNMAPPED) {
                kprintf("  mapping: not present in active page tables\n");
            } else {
                kprintf("  mapping: non-canonical virtual address\n");
            }
        }
        kprintf("  rip=0x%016lx cs=0x%04lx rflags=0x%016lx\n",
                r->rip, r->cs, r->rflags);
        kprintf("  rax=0x%016lx rbx=0x%016lx rcx=0x%016lx\n",
                r->rax, r->rbx, r->rcx);
        kprintf("  rdx=0x%016lx rsi=0x%016lx rdi=0x%016lx\n",
                r->rdx, r->rsi, r->rdi);
        kprintf("  rbp=0x%016lx rsp=0x%016lx\n", r->rbp, r->rsp);
        kpanic("unhandled CPU exception");
    }

    if (r->int_no >= 32 && r->int_no < 48) {
        uint8_t irq = (uint8_t)(r->int_no - 32);
        isr_handler_t handler = irq_handlers[irq];
        if (handler != NULL) {
            handler(r);
        }
        pic_eoi(irq);
        sched_on_irq(r);
    }
}
