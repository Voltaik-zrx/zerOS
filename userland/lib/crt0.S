.section .text
.code64
.global _start
.type _start, @function
_start:
    xorq %rbp, %rbp
    call main
    movl %eax, %edi
    movq $1, %rax          /* SYS_EXIT */
    int $0x80
1:
    jmp 1b
.size _start, . - _start

.global __zeros_signal_restorer
.type __zeros_signal_restorer, @function
__zeros_signal_restorer:
    movq $32, %rax             /* SYS_SIGRETURN */
    int $0x80
    ud2
.size __zeros_signal_restorer, . - __zeros_signal_restorer

.section .note.GNU-stack, "", @progbits
