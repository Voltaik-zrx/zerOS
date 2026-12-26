/* Context switch and first ring-3 entry for Zerox. */
.section .text
.code64

/* struct context offsets (see proc_internal.h):
 * 0 rbx, 8 rbp, 16 r12, 24 r13, 32 r14, 40 r15, 48 ra, 56 rsp
 */
.global swtch
.type swtch, @function
swtch:
    movq %rbx, 0(%rdi)
    movq %rbp, 8(%rdi)
    movq %r12, 16(%rdi)
    movq %r13, 24(%rdi)
    movq %r14, 32(%rdi)
    movq %r15, 40(%rdi)
    movq (%rsp), %rax
    movq %rax, 48(%rdi)
    leaq 8(%rsp), %rax
    movq %rax, 56(%rdi)

    movq 0(%rsi), %rbx
    movq 8(%rsi), %rbp
    movq 16(%rsi), %r12
    movq 24(%rsi), %r13
    movq 32(%rsi), %r14
    movq 40(%rsi), %r15
    movq 56(%rsi), %rsp
    movq 48(%rsi), %rax
    jmp *%rax
.size swtch, . - swtch

/* void task_enter_user(struct regs *r) -- enter ring 3 from a saved frame.
 * struct regs offsets:
 * 0 r15, 8 r14, 16 r13, 24 r12, 32 r11, 40 r10, 48 r9, 56 r8,
 * 64 rdi, 72 rsi, 80 rbp, 88 rbx, 96 rdx, 104 rcx, 112 rax,
 * 120 int_no, 128 err_code, 136 rip, 144 cs, 152 rflags, 160 rsp, 168 ss.
 */
.global task_enter_user
.type task_enter_user, @function
task_enter_user:
    movq %rdi, %rbx
    pushq 168(%rbx)
    pushq 160(%rbx)
    pushq 152(%rbx)
    pushq 144(%rbx)
    pushq 136(%rbx)
    movq 0(%rbx), %r15
    movq 8(%rbx), %r14
    movq 16(%rbx), %r13
    movq 24(%rbx), %r12
    movq 32(%rbx), %r11
    movq 40(%rbx), %r10
    movq 48(%rbx), %r9
    movq 56(%rbx), %r8
    movq 72(%rbx), %rsi
    movq 80(%rbx), %rbp
    movq 96(%rbx), %rdx
    movq 104(%rbx), %rcx
    movq 112(%rbx), %rax
    movq 64(%rbx), %rdi
    movq 88(%rbx), %rbx
    iretq
.size task_enter_user, . - task_enter_user

.section .note.GNU-stack, "", @progbits
