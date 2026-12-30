#ifndef ZEROS_USER_UNISTD_H
#define ZEROS_USER_UNISTD_H

#include <zeros/syscall.h>

long syscall6(long nr, long a1, long a2, long a3, long a4, long a5, long a6);

long write(int fd, const void *buf, unsigned long len);
long read(int fd, void *buf, unsigned long len);
int open(const char *path, int flags);
int unlink(const char *path);
int rename(const char *oldpath, const char *newpath);
int close(int fd);
int dup(int fd);
int dup2(int oldfd, int newfd);
int fcntl(int fd, int command, long argument);
int pipe(int pipefd[2]);
long lseek(int fd, long offset, int whence);
int stat(const char *path, struct zeros_stat *st);
long getdents(int fd, struct zeros_dirent *buf, unsigned long len);
int chdir(const char *path);
long getcwd(char *buf, unsigned long len);
int fork(void);
int exec(const char *path);
int execve(const char *path, char *const argv[]);
int waitpid(int pid, int *status);
int waitpid_options(int pid, int *status, int options);
int kill(int pid, int sig);
int sigaction(int sig, const struct zeros_sigaction *action,
              struct zeros_sigaction *old_action);
int getpgid(int pid);
int setpgid(int pid, int pgid);
int setsid(void);
int tcgetpgrp(int fd);
int tcsetpgrp(int fd, int pgid);
int mount(int drive, int partition, const char *mountpoint);
int reboot_system(void);
int poweroff_system(void);
void _exit(int status) __attribute__((noreturn));
int getpid(void);
int getppid(void);
unsigned int getuid(void);
int setuid(unsigned int uid);
void yield(void);
void sleep_ms(unsigned int ms);
unsigned long ticks(void);
long brk(void *addr);
void *mmap(void *addr, unsigned long len, int prot, int flags);
int munmap(void *addr, unsigned long len);
void __zeros_signal_restorer(void);

void *memset(void *dst, int value, unsigned long n);
void *memcpy(void *dst, const void *src, unsigned long n);
void *memmove(void *dst, const void *src, unsigned long n);
int memcmp(const void *a, const void *b, unsigned long n);
unsigned long strlen(const char *s);
int strcmp(const char *a, const char *b);
char *strchr(const char *s, int c);
void puts(const char *s);
void putchar(char c);
void put_int(long v);
void put_hex(unsigned long v);

#endif
