#ifndef ZEROX_PROC_H
#define ZEROX_PROC_H

#include <zerox/types.h>

struct regs;

void proc_init(void);

/* Spawn an embedded user ELF as a ring-3 process. Returns pid or -errno. */
int proc_spawn(const uint8_t *elf, size_t len, const char *name);
int proc_spawn_builtin(const char *name);
int proc_waitpid(int pid, int *status);
int proc_fork(struct regs *r);
int proc_exec(struct regs *r, const char *name);
void proc_exit(int status) __attribute__((noreturn));
void proc_user_exception(struct regs *r) __attribute__((noreturn));

int proc_getpid(void);
int proc_getppid(void);
void proc_yield(void);
void proc_sleep(uint32_t ms);
int64_t proc_brk(int64_t addr);
int64_t proc_mmap(uint64_t addr, uint64_t len, int prot, int flags);
int64_t proc_munmap(uint64_t addr, uint64_t len);
void proc_list(void);

/* Scheduler hooks. */
void sched_timer_tick(void);
void sched_on_irq(struct regs *r);

/* Syscall entry point called by the IDT dispatcher for int 0x80. */
void syscall_dispatch(struct regs *r);

#endif
