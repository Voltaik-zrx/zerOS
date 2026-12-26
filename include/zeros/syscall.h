#ifndef ZEROS_SYSCALL_H
#define ZEROS_SYSCALL_H

/* Zerox int 0x80 syscall numbers. */
#define SYS_EXIT     1
#define SYS_READ     2
#define SYS_WRITE    3
#define SYS_FORK     4
#define SYS_EXEC     5
#define SYS_WAITPID  6
#define SYS_GETPID   7
#define SYS_GETPPID  8
#define SYS_YIELD    9
#define SYS_SLEEP    10
#define SYS_TICKS    11
#define SYS_BRK      12
#define SYS_MMAP     13
#define SYS_MUNMAP   14
#define SYS_UNAME    15

/* errno values (returned negated in rax). */
#define ZE_OK       0
#define ZE_PERM     1
#define ZE_NOENT    2
#define ZE_AGAIN    11
#define ZE_NOMEM    12
#define ZE_FAULT    14
#define ZE_INVAL    22
#define ZE_CHILD    10
#define ZE_NOSYS    38

/* mmap prot/flags (minimal). */
#define ZPROT_NONE  0
#define ZPROT_READ  1
#define ZPROT_WRITE 2
#define ZPROT_EXEC  4
#define ZMAP_PRIVATE   0x02
#define ZMAP_ANONYMOUS 0x20

#endif
