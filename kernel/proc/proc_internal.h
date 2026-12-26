#ifndef ZEROX_PROC_INTERNAL_H
#define ZEROX_PROC_INTERNAL_H

#include <zerox/types.h>
#include <zerox/idt.h>
#include <zerox/proc.h>

#define TASK_KSTACK_SIZE 16384UL

struct context {
    uint64_t rbx;
    uint64_t rbp;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
    uint64_t ra;
    uint64_t rsp;
};

/* ELF loader (elf.c). */
int elf_load(uint64_t pml4_phys, const uint8_t *data, size_t len,
             uint64_t *entry_out, uint64_t *brk_out);

/* Assembly helpers (proc_asm.S). */
void swtch(struct context *old, struct context *new);
void task_enter_user(struct regs *r) __attribute__((noreturn));

/* User memory copy helpers (syscall.c). */
int copy_from_user(void *dst, uint64_t uaddr, size_t n);
int copy_to_user(uint64_t uaddr, const void *src, size_t n);
int copy_user_string(char *dst, uint64_t uaddr, size_t max);

const uint8_t *proc_lookup_program(const char *name, size_t *len);

#endif
