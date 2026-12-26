#ifndef ZEROS_USER_UNISTD_H
#define ZEROS_USER_UNISTD_H

#include <zeros/syscall.h>

long syscall6(long nr, long a1, long a2, long a3, long a4, long a5, long a6);

long write(int fd, const void *buf, unsigned long len);
long read(int fd, void *buf, unsigned long len);
int fork(void);
int exec(const char *path);
int waitpid(int pid, int *status);
void _exit(int status) __attribute__((noreturn));
int getpid(void);
int getppid(void);
void yield(void);
void sleep_ms(unsigned int ms);
unsigned long ticks(void);
long brk(void *addr);
void *mmap(void *addr, unsigned long len, int prot, int flags);
int munmap(void *addr, unsigned long len);

void *memset(void *dst, int value, unsigned long n);
void *memcpy(void *dst, const void *src, unsigned long n);
void *memmove(void *dst, const void *src, unsigned long n);
int memcmp(const void *a, const void *b, unsigned long n);
unsigned long strlen(const char *s);
int strcmp(const char *a, const char *b);
void puts(const char *s);
void putchar(char c);
void put_int(long v);
void put_hex(unsigned long v);

#endif
