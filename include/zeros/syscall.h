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
#define SYS_OPEN     16
#define SYS_CLOSE    17
#define SYS_LSEEK    18
#define SYS_STAT     19
#define SYS_GETDENTS 20
#define SYS_CHDIR    21
#define SYS_GETCWD   22
#define SYS_DUP      23
#define SYS_DUP2     24
#define SYS_FCNTL    25
#define SYS_PIPE     26
#define SYS_KILL     27
#define SYS_SIGACTION 28
#define SYS_GETPGID  29
#define SYS_SETPGID  30
#define SYS_SETSID   31
#define SYS_SIGRETURN 32
#define SYS_TCGETPGRP 33
#define SYS_TCSETPGRP 34
#define SYS_MOUNT     35
#define SYS_REBOOT    36
#define SYS_POWEROFF  37
#define SYS_UNLINK    38
#define SYS_GETUID    39
#define SYS_SETUID    40
#define SYS_RENAME    41

/* errno values (returned negated in rax). */
#define ZE_OK       0
#define ZE_PERM     1
#define ZE_NOENT    2
#define ZE_SRCH     3
#define ZE_INTR     4
#define ZE_IO       5
#define ZE_BUSY     16
#define ZE_2BIG     7
#define ZE_NOEXEC   8
#define ZE_BADF     9
#define ZE_PIPE     32
#define ZE_CHILD    10
#define ZE_AGAIN    11
#define ZE_NOMEM    12
#define ZE_ACCES    13
#define ZE_FAULT    14
#define ZE_EXIST    17
#define ZE_NOTDIR   20
#define ZE_ISDIR    21
#define ZE_INVAL    22
#define ZE_MFILE    24
#define ZE_NOTTY    25
#define ZE_NOSPC    28
#define ZE_SPIPE    29
#define ZE_ROFS     30
#define ZE_RANGE    34
#define ZE_NAMETOOLONG 36
#define ZE_NOSYS    38
#define ZE_NOTEMPTY 39

/* mmap prot/flags (minimal). */
#define ZPROT_NONE  0
#define ZPROT_READ  1
#define ZPROT_WRITE 2
#define ZPROT_EXEC  4
#define ZMAP_PRIVATE   0x02
#define ZMAP_ANONYMOUS 0x20

/* File descriptor / VFS limits (shared kernel and userland ABI). */
#define ZEROS_MAX_FDS   16
#define ZEROS_NAME_MAX  32
#define ZEROS_PATH_MAX  128
#define ZEROS_ARG_MAX   16
#define ZEROS_ARG_LEN   128

/* open() flags. */
#define ZO_RDONLY   0x0
#define ZO_WRONLY   0x1
#define ZO_RDWR     0x2
#define ZO_ACCMODE  0x3
#define ZO_CREAT    0x40
#define ZO_TRUNC    0x200
#define ZO_APPEND   0x400
#define ZO_NONBLOCK 0x800

/* dup/fcntl descriptor operations. */
#define ZFC_DUPFD    0
#define ZFC_GETFD    1
#define ZFC_SETFD    2
#define ZFC_GETFL    3
#define ZFC_SETFL    4
#define ZFD_CLOEXEC  0x1

/* Bounded byte capacity of an anonymous pipe. */
#define ZPIPE_BUF_SIZE 4096

/* Initial process-control signal ABI: default/ignore dispositions only. */
#define ZNSIG       32
#define ZSIG_DFL    0
#define ZSIG_IGN    1
#define ZSIGKILL    9
#define ZSIGCONT    18
#define ZSIGSTOP    19
#define ZSIGTSTP    20
#define ZSIGINT     2
#define ZSIGTERM    15

/* waitpid options and status helpers. */
#define ZWNOHANG    0x1
#define ZWUNTRACED  0x2
#define ZWIFSTOPPED(status) (((status) & 0xff) == 0x7f)
#define ZWSTOPSIG(status)   (((status) >> 8) & 0xff)

struct zeros_sigaction {
    unsigned long handler;
    unsigned long mask;
    unsigned int flags;
    unsigned long restorer;
};

/* lseek() whence. */
#define ZSEEK_SET 0
#define ZSEEK_CUR 1
#define ZSEEK_END 2

/* Node types reported by stat() and getdents(). */
#define ZDT_DIR  1
#define ZDT_FILE 2

struct zeros_stat {
    unsigned int type;
    unsigned int reserved;
    unsigned long size;
    unsigned int owner_uid;
    unsigned int owner_pid;
};

struct zeros_dirent {
    unsigned int type;
    char name[ZEROS_NAME_MAX];
};

#endif
