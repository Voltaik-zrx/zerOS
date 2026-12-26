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
.section .note.GNU-stack, "", @progbits
