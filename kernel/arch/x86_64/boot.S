/*
 * Zerox x86_64 boot entry.
 *
 * GRUB enters here in 32-bit protected mode (Multiboot 1). We build identity
 * page tables for the first 1 GiB with 2 MiB huge pages, enable PAE + LME +
 * paging, far-jump into a 64-bit code segment, and call kernel_main().
 */

.set ALIGN,     1 << 0
.set MEMINFO,   1 << 1
.set FLAGS,     ALIGN | MEMINFO
.set MAGIC,     0x1BADB002
.set CHECKSUM,  -(MAGIC + FLAGS)

.section .multiboot, "a"
.align 4
.long MAGIC
.long FLAGS
.long CHECKSUM

.section .data
.align 8
boot_magic: .quad 0
boot_info:  .quad 0

.align 8
boot_gdt:
    .quad 0x0000000000000000   /* 0x00: null */
    .quad 0x00AF9A000000FFFF   /* 0x08: 64-bit kernel code */
    .quad 0x00CF92000000FFFF   /* 0x10: kernel data */
boot_gdt_end:
boot_gdt_ptr:
    .word boot_gdt_end - boot_gdt - 1
    .long boot_gdt

.section .bss
.align 4096
.global boot_pml4
boot_pml4:
    .skip 4096
.align 4096
.global boot_pdpt
boot_pdpt:
    .skip 4096
.align 4096
.global boot_pd
boot_pd:
    .skip 4096

.align 16
stack_bottom:
    .skip 32768
.global stack_top
stack_top:

.section .text
.code32
.global _start
.type _start, @function
_start:
    cli
    movl %eax, boot_magic
    movl %ebx, boot_info

    /* Zero PML4, PDPT and PD. */
    xorl %eax, %eax
    leal boot_pml4, %edi
    movl $1024, %ecx
    rep stosl
    leal boot_pdpt, %edi
    movl $1024, %ecx
    rep stosl
    leal boot_pd, %edi
    movl $1024, %ecx
    rep stosl

    /* PML4[0] -> PDPT, PDPT[0] -> PD (present + writable). */
    leal boot_pdpt, %eax
    orl $0x03, %eax
    movl %eax, boot_pml4
    leal boot_pd, %eax
    orl $0x03, %eax
    movl %eax, boot_pdpt

    /* PD: 512 x 2 MiB identity huge pages = first 1 GiB. */
    leal boot_pd, %edi
    xorl %ecx, %ecx
1:
    movl %ecx, %eax
    shll $21, %eax             /* ecx * 2 MiB */
    orl $0x83, %eax            /* present + writable + PS */
    movl %eax, (%edi,%ecx,8)
    movl $0, 4(%edi,%ecx,8)
    incl %ecx
    cmpl $512, %ecx
    jl 1b

    /* Enable PAE. */
    movl %cr4, %eax
    orl $(1 << 5), %eax
    movl %eax, %cr4

    /* Load PML4 into CR3. */
    leal boot_pml4, %eax
    movl %eax, %cr3

    /* Set EFER.LME (long mode enable). */
    movl $0xC0000080, %ecx
    rdmsr
    orl $(1 << 8), %eax
    wrmsr

    /* Enable paging (enters compatibility mode until the far jump). */
    movl %cr0, %eax
    orl $0x80000000, %eax
    movl %eax, %cr0

    /* Load our GDT and jump to the 64-bit code segment. */
    lgdt boot_gdt_ptr
    ljmp $0x08, $long_mode_start

.code64
long_mode_start:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss

    mov $stack_top, %rsp
    and $-16, %rsp
    xor %rbp, %rbp

    mov boot_magic(%rip), %edi
    mov boot_info(%rip), %esi
    call kernel_main

halt64:
    cli
    hlt
    jmp halt64
.size _start, . - _start

.section .note.GNU-stack, "", @progbits
