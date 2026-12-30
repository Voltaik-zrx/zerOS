#include <zeros/unistd.h>

long syscall6(long nr, long a1, long a2, long a3, long a4, long a5, long a6)
{
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    register long r9 __asm__("r9") = a6;
    __asm__ volatile("int $0x80"
                     : "+a"(nr)
                     : "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return nr;
}

long write(int fd, const void *buf, unsigned long len)
{
    return syscall6(SYS_WRITE, fd, (long)buf, (long)len, 0, 0, 0);
}

long read(int fd, void *buf, unsigned long len)
{
    return syscall6(SYS_READ, fd, (long)buf, (long)len, 0, 0, 0);
}

int open(const char *path, int flags)
{
    return (int)syscall6(SYS_OPEN, (long)path, flags, 0, 0, 0, 0);
}

int unlink(const char *path)
{
    return (int)syscall6(SYS_UNLINK, (long)path, 0, 0, 0, 0, 0);
}

int rename(const char *oldpath, const char *newpath)
{
    return (int)syscall6(SYS_RENAME, (long)oldpath, (long)newpath, 0, 0, 0, 0);
}

int close(int fd)
{
    return (int)syscall6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

int dup(int fd)
{
    return (int)syscall6(SYS_DUP, fd, 0, 0, 0, 0, 0);
}

int dup2(int oldfd, int newfd)
{
    return (int)syscall6(SYS_DUP2, oldfd, newfd, 0, 0, 0, 0);
}

int fcntl(int fd, int command, long argument)
{
    return (int)syscall6(SYS_FCNTL, fd, command, argument, 0, 0, 0);
}

int pipe(int pipefd[2])
{
    return (int)syscall6(SYS_PIPE, (long)pipefd, 0, 0, 0, 0, 0);
}

long lseek(int fd, long offset, int whence)
{
    return syscall6(SYS_LSEEK, fd, offset, whence, 0, 0, 0);
}

int stat(const char *path, struct zeros_stat *st)
{
    return (int)syscall6(SYS_STAT, (long)path, (long)st, 0, 0, 0, 0);
}

long getdents(int fd, struct zeros_dirent *buf, unsigned long len)
{
    return syscall6(SYS_GETDENTS, fd, (long)buf, (long)len, 0, 0, 0);
}

int chdir(const char *path)
{
    return (int)syscall6(SYS_CHDIR, (long)path, 0, 0, 0, 0, 0);
}

long getcwd(char *buf, unsigned long len)
{
    return syscall6(SYS_GETCWD, (long)buf, (long)len, 0, 0, 0, 0);
}

int fork(void)
{
    return (int)syscall6(SYS_FORK, 0, 0, 0, 0, 0, 0);
}

int exec(const char *path)
{
    return (int)syscall6(SYS_EXEC, (long)path, 0, 0, 0, 0, 0);
}

int execve(const char *path, char *const argv[])
{
    return (int)syscall6(SYS_EXEC, (long)path, (long)argv, 0, 0, 0, 0);
}

int waitpid(int pid, int *status)
{
    return waitpid_options(pid, status, 0);
}

int waitpid_options(int pid, int *status, int options)
{
    return (int)syscall6(SYS_WAITPID, pid, (long)status, options, 0, 0, 0);
}

int kill(int pid, int sig)
{
    return (int)syscall6(SYS_KILL, pid, sig, 0, 0, 0, 0);
}

int sigaction(int sig, const struct zeros_sigaction *action,
              struct zeros_sigaction *old_action)
{
    struct zeros_sigaction installed;
    const struct zeros_sigaction *action_arg = action;
    if (action != 0 && action->handler > ZSIG_IGN) {
        installed = *action;
        installed.restorer = (unsigned long)__zeros_signal_restorer;
        action_arg = &installed;
    }
    return (int)syscall6(SYS_SIGACTION, sig, (long)action_arg,
                         (long)old_action, 0, 0, 0);
}

int getpgid(int pid)
{
    return (int)syscall6(SYS_GETPGID, pid, 0, 0, 0, 0, 0);
}

int setpgid(int pid, int pgid)
{
    return (int)syscall6(SYS_SETPGID, pid, pgid, 0, 0, 0, 0);
}

int setsid(void)
{
    return (int)syscall6(SYS_SETSID, 0, 0, 0, 0, 0, 0);
}

int tcgetpgrp(int fd)
{
    return (int)syscall6(SYS_TCGETPGRP, fd, 0, 0, 0, 0, 0);
}

int tcsetpgrp(int fd, int pgid)
{
    return (int)syscall6(SYS_TCSETPGRP, fd, pgid, 0, 0, 0, 0);
}

int mount(int drive, int partition, const char *mountpoint)
{
    return (int)syscall6(SYS_MOUNT, drive, partition, (long)mountpoint,
                         0, 0, 0);
}

int reboot_system(void)
{
    return (int)syscall6(SYS_REBOOT, 0, 0, 0, 0, 0, 0);
}

int poweroff_system(void)
{
    return (int)syscall6(SYS_POWEROFF, 0, 0, 0, 0, 0, 0);
}

void _exit(int status)
{
    syscall6(SYS_EXIT, status, 0, 0, 0, 0, 0);
    for (;;) {
    }
}

int getpid(void)
{
    return (int)syscall6(SYS_GETPID, 0, 0, 0, 0, 0, 0);
}

int getppid(void)
{
    return (int)syscall6(SYS_GETPPID, 0, 0, 0, 0, 0, 0);
}

unsigned int getuid(void)
{
    return (unsigned int)syscall6(SYS_GETUID, 0, 0, 0, 0, 0, 0);
}

int setuid(unsigned int uid)
{
    return (int)syscall6(SYS_SETUID, (long)uid, 0, 0, 0, 0, 0);
}

void yield(void)
{
    (void)syscall6(SYS_YIELD, 0, 0, 0, 0, 0, 0);
}

void sleep_ms(unsigned int ms)
{
    (void)syscall6(SYS_SLEEP, ms, 0, 0, 0, 0, 0);
}

unsigned long ticks(void)
{
    return (unsigned long)syscall6(SYS_TICKS, 0, 0, 0, 0, 0, 0);
}

long brk(void *addr)
{
    return syscall6(SYS_BRK, (long)addr, 0, 0, 0, 0, 0);
}

void *mmap(void *addr, unsigned long len, int prot, int flags)
{
    long r = syscall6(SYS_MMAP, (long)addr, (long)len, prot, flags, 0, 0);
    return (void *)r;
}

int munmap(void *addr, unsigned long len)
{
    return (int)syscall6(SYS_MUNMAP, (long)addr, (long)len, 0, 0, 0, 0);
}
