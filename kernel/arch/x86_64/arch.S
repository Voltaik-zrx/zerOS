/* Low-level descriptor-table helpers for x86_64 */

.section .text
.code64

/* void gdt_flush(struct gdt_ptr *ptr) -- rdi = ptr */
.global gdt_flush
.type gdt_flush, @function
gdt_flush:
    lgdt (%rdi)
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss
    pushq $0x08
    leaq .Lgdt_done(%rip), %rax
    pushq %rax
    lretq
.Lgdt_done:
    ret
.size gdt_flush, . - gdt_flush

/* void idt_flush(struct idt_ptr *ptr) -- rdi = ptr */
.global idt_flush
.type idt_flush, @function
idt_flush:
    lidt (%rdi)
    ret
.size idt_flush, . - idt_flush

/* void tss_flush(void) */
.global tss_flush
.type tss_flush, @function
tss_flush:
    mov $0x28, %ax
    ltr %ax
    ret
.size tss_flush, . - tss_flush

.section .note.GNU-stack, "", @progbits
