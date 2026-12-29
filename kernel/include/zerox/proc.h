#ifndef ZEROX_PROC_H
#define ZEROX_PROC_H

#include <zerox/types.h>

struct regs;
struct vfs_node;
struct file;
struct zeros_sigaction;

void proc_init(void);

/* Spawn a user ELF from the VFS as a ring-3 process. Returns pid or -errno. */
int proc_spawn_path(const char *path);
int proc_spawn_builtin(const char *name);
int proc_spawn_builtin_argv(const char *name, const char *const *argv,
                            int argc);
int proc_start_init(const char *path);
int proc_waitpid(int pid, int *status, int options);
int proc_fork(struct regs *r);
int proc_exec(struct regs *r, const char *path,
              const char *const *argv, int argc);
void proc_exit(int status) __attribute__((noreturn));
void proc_user_exception(struct regs *r) __attribute__((noreturn));

int proc_getpid(void);
int proc_getppid(void);
int proc_getuid(void);
int proc_setuid(unsigned int uid);
int proc_kill(int pid, int sig);
int proc_sigaction(int sig, const struct zeros_sigaction *action,
                   struct zeros_sigaction *old_action);
int proc_sigreturn(struct regs *r);
void proc_deliver_signal(struct regs *r);
int proc_signal_pending(void);
int proc_block_on(const void *channel);
int proc_getpgid(int pid);
int proc_setpgid(int pid, int pgid);
int proc_setsid(void);
int proc_tcgetpgrp(int fd);
int proc_tcsetpgrp(int fd, int pgid);
void proc_terminal_signal(int sig);
int proc_console_user_claimed(void);
void proc_yield(void);
void proc_sleep(uint32_t ms);
uint32_t proc_sleep_ms_to_ticks(uint32_t ms);
int64_t proc_brk(int64_t addr);
int64_t proc_mmap(uint64_t addr, uint64_t len, int prot, int flags);
int64_t proc_munmap(uint64_t addr, uint64_t len);
void proc_list(void);

/* Per-task file descriptors and working directory. */
struct file *proc_fd_get(int fd);
int proc_fd_install(struct file *f);   /* takes ownership of one reference */
int proc_fd_close(int fd);
int proc_fd_dup(int fd, int minimum);
int proc_fd_dup2(int oldfd, int newfd);
int proc_fd_fcntl(int fd, int command, long argument);
void proc_wake_channel(const void *channel);
int copy_from_user(void *dst, uint64_t uaddr, size_t n);
int copy_to_user(uint64_t uaddr, const void *src, size_t n);
struct vfs_node *proc_cwd_node(void);
int proc_chdir_node(struct vfs_node *node);
int proc_node_referenced(const struct vfs_node *node);

/* Scheduler hooks. */
void sched_timer_tick(void);
void sched_on_irq(struct regs *r);

/* Syscall entry point called by the IDT dispatcher for int 0x80. */
void syscall_dispatch(struct regs *r);

#endif
