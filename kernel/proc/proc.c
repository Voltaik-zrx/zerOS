/*
 * Zerox processes, file descriptors and round-robin scheduler.
 *
 * Task 0 is the kernel shell and runs on the boot stack. Ring-3 tasks have a
 * private PML4 (vmm_create_as), a 16 KiB kernel stack and a small file
 * descriptor table. Context switches always happen in ring 0 with interrupts
 * disabled; swtch() saves the kernel context and the CPU returns to user mode
 * via iretq from the saved trap frame. Timer IRQs preempt ring-3 tasks only.
 */

#include "proc_internal.h"
#include <zerox/gdt.h>
#include <zerox/vmm.h>
#include <zerox/pmm.h>
#include <zerox/kheap.h>
#include <zerox/string.h>
#include <zerox/kprintf.h>
#include <zerox/timer.h>
#include <zerox/console.h>
#include <zerox/serial.h>
#include <zerox/keyboard.h>
#include <zerox/vfs.h>
#include <zerox/file.h>
#include <zeros/abi.h>
#include <zeros/syscall.h>

#define MAX_TASKS 32
#define TIME_SLICE_TICKS 2
#define ARGV_STACK_LIMIT 32768ULL

enum task_state {
    TASK_UNUSED = 0,
    TASK_RUNNABLE,
    TASK_RUNNING,
    TASK_SLEEPING,
    TASK_STOPPED,
    TASK_ZOMBIE
};

struct task {
    int pid;
    int ppid;
    int pgid;
    int sid;
    enum task_state state;
    int is_user;
    unsigned int uid;
    int exit_code;
    int stop_signal;
    int quantum;
    int wait_pid;
    int orphaned;
    const void *wait_channel;
    uint32_t wake_tick;
    uint64_t cr3;
    uint8_t *kstack_base;
    uint64_t kstack_top;
    struct context ctx;
    struct regs user_tf;
    uint64_t brk_start;
    uint64_t brk_cur;
    uint64_t mmap_next;
    struct file *fds[ZEROS_MAX_FDS];
    uint32_t fd_flags[ZEROS_MAX_FDS];
    struct vfs_node *cwd;
    struct zeros_sigaction sigactions[ZNSIG];
    uint64_t pending_signals;
    uint64_t blocked_signals;
    struct regs saved_signal_regs;
    uint64_t saved_signal_mask;
    int in_signal_handler;
    char name[16];
};

extern uint8_t stack_top[];

static struct task tasks[MAX_TASKS];
static struct task *current;
static int next_pid = 1;
static volatile int need_resched;
static int console_sid = -1;
static int console_fg_pgid = -1;

static uint64_t align_down_u64(uint64_t v, uint64_t a)
{
    return v & ~(a - 1);
}

static uint64_t align_up_u64(uint64_t v, uint64_t a)
{
    return (v + a - 1) & ~(a - 1);
}

static struct task *find_task(int pid)
{
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_UNUSED && tasks[i].pid == pid) {
            return &tasks[i];
        }
    }
    return NULL;
}

static struct task *alloc_slot(void)
{
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED) {
            return &tasks[i];
        }
    }
    return NULL;
}

static void copy_name(char *dst, const char *src, size_t cap)
{
    size_t i = 0;
    if (src != NULL) {
        while (src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

void proc_init(void)
{
    memset(tasks, 0, sizeof(tasks));
    current = &tasks[0];
    current->pid = 0;
    current->ppid = 0;
    current->pgid = 0;
    current->sid = 0;
    current->state = TASK_RUNNING;
    current->is_user = 0;
    current->uid = 0;
    current->cr3 = vmm_kernel_pml4();
    current->kstack_top = (uint64_t)(uintptr_t)stack_top;
    current->cwd = vfs_root();
    strncpy(current->name, "kshell", sizeof(current->name) - 1);
    next_pid = 1;
    need_resched = 0;
    console_sid = -1;
    console_fg_pgid = -1;
    gdt_set_kernel_stack(current->kstack_top);
}

static void setup_initial_tf(struct task *t, uint64_t entry, uint64_t rsp)
{
    memset(&t->user_tf, 0, sizeof(t->user_tf));
    t->user_tf.rip = entry;
    t->user_tf.cs = ZEROS_USER_CS;
    t->user_tf.rflags = ZEROS_USER_RFLAGS;
    t->user_tf.rsp = rsp;
    t->user_tf.ss = ZEROS_USER_DS;
}

/* Forward declaration; task_launch is the fresh-task entry trampoline. */
static void task_launch(void);

static struct task *prepare_task_slot(const char *name, uint64_t cr3,
                                      uint8_t *kstack)
{
    struct task *t = alloc_slot();
    if (t == NULL) {
        return NULL;
    }
    memset(t, 0, sizeof(*t));
    t->pid = next_pid++;
    if (next_pid <= 0) {
        next_pid = 1;
    }
    t->ppid = current ? current->pid : 0;
    t->pgid = (current == NULL || current->pid == 0)
        ? t->pid : current->pgid;
    t->sid = (current == NULL || current->pid == 0)
        ? t->pid : current->sid;
    t->state = TASK_RUNNABLE;
    t->is_user = 1;
    t->uid = (current != NULL) ? current->uid : 0;
    t->cr3 = cr3;
    t->kstack_base = kstack;
    t->kstack_top = align_down_u64((uint64_t)(uintptr_t)(kstack + TASK_KSTACK_SIZE), 16);
    t->cwd = (current != NULL && current->cwd != NULL) ? current->cwd
                                                       : vfs_root();
    copy_name(t->name, name, sizeof(t->name));
    t->ctx.ra = (uint64_t)(uintptr_t)task_launch;
    t->ctx.rsp = t->kstack_top - 8;
    t->mmap_next = ZEROS_USER_MMAP_BASE;
    return t;
}

/* Store argv strings and the NULL-terminated pointer array on the new user
 * stack. Initial register state carries argc in rdi and argv in rsi. */
static int write_as_bytes(uint64_t as, uint64_t va, const void *src, size_t n)
{
    if (va < ZEROS_USER_BASE || va >= ZEROS_USER_TOP ||
        n > ZEROS_USER_TOP - va) {
        return -ZE_FAULT;
    }
    const uint8_t *s = (const uint8_t *)src;
    size_t done = 0;
    while (done < n) {
        uint64_t a = va + done;
        uint64_t page = a & ~(VMM_PAGE_SIZE - 1);
        size_t off = (size_t)(a & (VMM_PAGE_SIZE - 1));
        size_t chunk = VMM_PAGE_SIZE - off;
        if (chunk > n - done) {
            chunk = n - done;
        }
        uint64_t pa = 0;
        uint64_t flags = 0;
        if (vmm_lookup_as(as, page, &pa, &flags) != VMM_OK ||
            !(flags & VMM_PAGE_USER) || !(flags & VMM_PAGE_WRITE) ||
            (flags & VMM_PAGE_HUGE)) {
            return -ZE_FAULT;
        }
        memcpy((void *)(uintptr_t)(pa + off), s + done, chunk);
        done += chunk;
    }
    return 0;
}

static int setup_argv(uint64_t as, const char *const *argv, int argc,
                      uint64_t *rsp_out, uint64_t *argv_out, int *argc_out)
{
    if (argv == NULL || argc <= 0 || argc > ZEROS_ARG_MAX) {
        return -ZE_2BIG;
    }
    uint64_t offs[ZEROS_ARG_MAX];
    uint64_t total = 0;
    for (int i = 0; i < argc; i++) {
        if (argv[i] == NULL) {
            return -ZE_INVAL;
        }
        size_t len = strlen(argv[i]) + 1;
        if (len > ZEROS_ARG_LEN) {
            return -ZE_2BIG;
        }
        offs[i] = total;
        total += (uint64_t)len;
        if (total > ARGV_STACK_LIMIT) {
            return -ZE_2BIG;
        }
    }

    uint64_t stack_bottom =
        ZEROS_USER_STACK_TOP - (uint64_t)ZEROS_USER_STACK_PAGES * VMM_PAGE_SIZE;
    uint64_t str_base = ZEROS_USER_STACK_TOP - total;
    for (int i = 0; i < argc; i++) {
        size_t len = strlen(argv[i]) + 1;
        int rc = write_as_bytes(as, str_base + offs[i], argv[i], len);
        if (rc != 0) {
            return rc;
        }
    }

    uint64_t ptr_base =
        align_down_u64(str_base, 8) - (uint64_t)(argc + 1) * sizeof(uint64_t);
    for (int i = 0; i < argc; i++) {
        uint64_t uptr = str_base + offs[i];
        int rc = write_as_bytes(as, ptr_base + (uint64_t)i * sizeof(uint64_t),
                                &uptr, sizeof(uptr));
        if (rc != 0) {
            return rc;
        }
    }
    uint64_t null_ptr = 0;
    int rc = write_as_bytes(as, ptr_base + (uint64_t)argc * sizeof(uint64_t),
                            &null_ptr, sizeof(null_ptr));
    if (rc != 0) {
        return rc;
    }

    uint64_t rsp = align_down_u64(ptr_base, 16) - 16;
    if (rsp < stack_bottom + 64) {
        return -ZE_2BIG;
    }
    *rsp_out = rsp;
    *argv_out = ptr_base;
    *argc_out = argc;
    return 0;
}

static int spawn_node_ex(struct vfs_node *node, const char *name,
                         const char *const *argv, int argc, int boot_init)
{
    if (node == NULL || node->type != ZDT_FILE || node->data == NULL ||
        node->size == 0) {
        return -ZE_NOEXEC;
    }
    if (alloc_slot() == NULL) {
        return -ZE_AGAIN;
    }
    if (argc <= 0 || argv == NULL) {
        return -ZE_INVAL;
    }

    struct file *fin = file_alloc_console(0, ZO_RDONLY);
    struct file *fout = file_alloc_console(1, ZO_WRONLY);
    struct file *ferr = file_alloc_console(2, ZO_WRONLY);
    if (fin == NULL || fout == NULL || ferr == NULL) {
        file_put(fin);
        file_put(fout);
        file_put(ferr);
        return -ZE_NOMEM;
    }

    uint8_t *kstack = kmalloc(TASK_KSTACK_SIZE);
    if (kstack == NULL) {
        file_put(fin);
        file_put(fout);
        file_put(ferr);
        return -ZE_NOMEM;
    }
    uint64_t as = vmm_create_as();
    if (as == 0) {
        kfree(kstack);
        file_put(fin);
        file_put(fout);
        file_put(ferr);
        return -ZE_NOMEM;
    }
    uint64_t entry = 0;
    uint64_t brk = 0;
    if (elf_load(as, node->data, node->size, &entry, &brk) != 0) {
        vmm_destroy_as(as);
        kfree(kstack);
        file_put(fin);
        file_put(fout);
        file_put(ferr);
        return -ZE_NOEXEC;
    }
    uint64_t argv_va = 0;
    uint64_t rsp = 0;
    int out_argc = 0;
    int arc = setup_argv(as, argv, argc, &rsp, &argv_va, &out_argc);
    if (arc != 0) {
        vmm_destroy_as(as);
        kfree(kstack);
        file_put(fin);
        file_put(fout);
        file_put(ferr);
        return arc;
    }

    struct task *t = prepare_task_slot(name, as, kstack);
    if (t == NULL) {
        vmm_destroy_as(as);
        kfree(kstack);
        file_put(fin);
        file_put(fout);
        file_put(ferr);
        return -ZE_AGAIN;
    }
    t->fds[0] = fin;
    t->fds[1] = fout;
    t->fds[2] = ferr;
    if (boot_init) {
        /* PID 1 runs outside the interactive console session so shells
         * started later can claim the controlling terminal. */
        t->sid = 0;
        t->pgid = 0;
    } else if (current != NULL && current->pid == 0 && console_sid < 0) {
        console_sid = t->sid;
        console_fg_pgid = t->pgid;
    }
    t->brk_start = brk;
    t->brk_cur = brk;
    setup_initial_tf(t, entry, rsp);
    t->user_tf.rdi = (uint64_t)out_argc;
    t->user_tf.rsi = argv_va;
    return t->pid;
}

static int spawn_path_ex(const char *path, int boot_init)
{
    if (path == NULL || path[0] == '\0') {
        return -ZE_NOENT;
    }
    struct vfs_node *node = NULL;
    int rc = vfs_lookup(vfs_root(), path, &node);
    if (rc != 0) {
        return rc;
    }
    if (node->type == ZDT_DIR) {
        return -ZE_ISDIR;
    }
    const char *base = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/') {
            base = p + 1;
        }
    }
    if (*base == '\0') {
        base = path;
    }
    char name[16];
    copy_name(name, base, sizeof(name));
    const char *argv[1] = { name };
    return spawn_node_ex(node, name, argv, 1, boot_init);
}

int proc_spawn_path(const char *path)
{
    return spawn_path_ex(path, 0);
}

int proc_start_init(const char *path)
{
    int rc = spawn_path_ex(path, 1);
    if (rc > 0) {
        kprintf("user: started systemz-init as pid %d\n", rc);
    }
    return rc;
}

int proc_spawn_builtin_argv(const char *name, const char *const *argv,
                            int argc)
{
    if (name == NULL || name[0] == '\0') {
        return -ZE_NOENT;
    }
    char path[ZEROS_PATH_MAX];
    size_t nlen = strlen(name);
    if (name[0] == '/') {
        if (nlen >= sizeof(path)) {
            return -ZE_NAMETOOLONG;
        }
        memcpy(path, name, nlen + 1);
    } else {
        if (nlen + 6 >= sizeof(path)) {
            return -ZE_NAMETOOLONG;
        }
        memcpy(path, "/bin/", 5);
        memcpy(path + 5, name, nlen + 1);
    }
    struct vfs_node *node = NULL;
    int rc = vfs_lookup(vfs_root(), path, &node);
    if (rc != 0) {
        return rc;
    }
    if (node->type == ZDT_DIR) {
        return -ZE_ISDIR;
    }
    const char *base = name;
    for (const char *p = name; *p != '\0'; p++) {
        if (*p == '/') {
            base = p + 1;
        }
    }
    if (*base == '\0') {
        base = name;
    }
    char task_name[16];
    copy_name(task_name, base, sizeof(task_name));
    if (argv == NULL || argc <= 0) {
        const char *single[1] = { task_name };
        return spawn_node_ex(node, task_name, single, 1, 0);
    }
    return spawn_node_ex(node, task_name, argv, argc, 0);
}

int proc_spawn_builtin(const char *name)
{
    return proc_spawn_builtin_argv(name, NULL, 0);
}

static void task_launch(void)
{
    struct task *t = current;
    task_enter_user(&t->user_tf);
    for (;;) {
    }
}

static void release_task_resources(struct task *t)
{
    for (int i = 0; i < ZEROS_MAX_FDS; i++) {
        if (t->fds[i] != NULL) {
            file_put(t->fds[i]);
            t->fds[i] = NULL;
        }
    }
    if (t->kstack_base != NULL) {
        kfree(t->kstack_base);
        t->kstack_base = NULL;
    }
    if (t->cr3 != 0 && t->cr3 != vmm_kernel_pml4()) {
        vmm_destroy_as(t->cr3);
        t->cr3 = 0;
    }
}

static void reap_orphan_zombies(void)
{
    struct task *reaper = &tasks[0];
    for (int i = 1; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (t == current || t->state != TASK_ZOMBIE || !t->orphaned) {
            continue;
        }
        if (reaper->state == TASK_SLEEPING &&
            (reaper->wait_pid == -1 || reaper->wait_pid == t->pid)) {
            continue;
        }
        release_task_resources(t);
        memset(t, 0, sizeof(*t));
    }
}

static struct task *pick_next(struct task *prev)
{
    int start = (int)(prev - tasks);
    for (int step = 1; step <= MAX_TASKS; step++) {
        struct task *t = &tasks[(start + step) % MAX_TASKS];
        if (t->state == TASK_RUNNABLE) {
            return t;
        }
    }
    return NULL;
}

static void schedule(void)
{
    __asm__ volatile("cli" ::: "memory");
    reap_orphan_zombies();
    struct task *prev = current;
    if (prev == NULL) {
        for (;;) {
            __asm__ volatile("hlt");
        }
    }
    if (prev->state == TASK_RUNNING) {
        prev->state = TASK_RUNNABLE;
    }

    for (;;) {
        struct task *next = pick_next(prev);
        if (next == NULL) {
            /* No runnable task: idle until the next timer interrupt wakes one. */
            __asm__ volatile("sti\n\thlt\n\tcli" ::: "memory");
            continue;
        }
        if (next == prev) {
            prev->state = TASK_RUNNING;
            prev->quantum = 0;
            need_resched = 0;
            return;
        }
        next->state = TASK_RUNNING;
        next->quantum = 0;
        need_resched = 0;
        current = next;
        gdt_set_kernel_stack(next->kstack_top);
        if (vmm_current_pml4() != next->cr3) {
            (void)vmm_switch_as(next->cr3);
        }
        swtch(&prev->ctx, &next->ctx);
        /* Resumed later with current == prev and prev's page tables active. */
        reap_orphan_zombies();
        return;
    }
}

static int waitpid_matches(int pid, const struct task *child)
{
    if (pid == -1) {
        return 1;
    }
    if (pid > 0) {
        return child->pid == pid;
    }
    if (pid < 0) {
        return child->pgid == -pid;
    }
    return child->pgid == current->pgid;
}

static void wake_parent(struct task *child)
{
    struct task *parent = find_task(child->ppid);
    if (parent != NULL && parent->state == TASK_SLEEPING &&
        parent->wake_tick == 0 &&
        waitpid_matches(parent->wait_pid, child)) {
        parent->state = TASK_RUNNABLE;
    }
}

static void terminate_current(int code) __attribute__((noreturn));

static void release_console_if_session_dead(int sid)
{
    if (console_sid != sid) {
        return;
    }
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_UNUSED && tasks[i].state != TASK_ZOMBIE &&
            tasks[i].sid == sid) {
            return;
        }
    }
    console_sid = -1;
    console_fg_pgid = -1;
}

static void terminate_current(int code)
{
    __asm__ volatile("cli" ::: "memory");
    struct task *t = current;
    if (t == NULL || t->pid == 0) {
        kpanic("attempted to terminate kernel shell task");
    }
    for (int i = 0; i < ZEROS_MAX_FDS; i++) {
        if (t->fds[i] != NULL) {
            file_put(t->fds[i]);
            t->fds[i] = NULL;
        }
    }
    /* Orphaned children are re-parented to the userland init (pid 1) when
     * it is alive; otherwise the kernel shell (pid 0) reaps them. */
    struct task *init_task = find_task(1);
    int reparent_to_init = (init_task != NULL && init_task != t &&
                            init_task->state != TASK_ZOMBIE);
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_UNUSED && tasks[i].pid != t->pid &&
            tasks[i].ppid == t->pid) {
            if (reparent_to_init) {
                tasks[i].ppid = 1;
                tasks[i].orphaned = 0;
            } else {
                tasks[i].ppid = 0;
                tasks[i].orphaned = 1;
            }
        }
    }
    t->exit_code = code;
    t->state = TASK_ZOMBIE;
    release_console_if_session_dead(t->sid);
    wake_parent(t);
    schedule();
    kpanic("terminated task was scheduled again");
}

void proc_exit(int status)
{
    terminate_current(status);
}

void proc_user_exception(struct regs *r)
{
    kprintf("\n[user] pid %d fault: vector %lu error=0x%lx rip=0x%016lx rsp=0x%016lx cs=0x%lx\n",
            current ? current->pid : -1, r->int_no, r->err_code,
            r->rip, r->rsp, r->cs);
    if (r->int_no == 14) {
        uint64_t cr2;
        __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
        kprintf("[user] page fault addr=0x%016lx (%s, %s, %s)\n", cr2,
                (r->err_code & 1) ? "protection" : "not-present",
                (r->err_code & 2) ? "write" : "read",
                (r->err_code & 4) ? "user" : "kernel");
    }
    terminate_current(128 + (int)r->int_no);
}

int proc_fork(struct regs *r)
{
    if (current == NULL || !current->is_user) {
        return -ZE_INVAL;
    }
    if (alloc_slot() == NULL) {
        return -ZE_AGAIN;
    }
    uint64_t as = vmm_clone_as(current->cr3);
    if (as == 0) {
        return -ZE_NOMEM;
    }
    uint8_t *kstack = kmalloc(TASK_KSTACK_SIZE);
    if (kstack == NULL) {
        vmm_destroy_as(as);
        return -ZE_NOMEM;
    }
    char name[16];
    copy_name(name, current->name, sizeof(name));
    struct task *child = prepare_task_slot(name, as, kstack);
    if (child == NULL) {
        vmm_destroy_as(as);
        kfree(kstack);
        return -ZE_AGAIN;
    }
    child->ppid = current->pid;
    child->pgid = current->pgid;
    child->sid = current->sid;
    child->uid = current->uid;
    child->cwd = current->cwd;
    child->brk_start = current->brk_start;
    child->brk_cur = current->brk_cur;
    child->mmap_next = current->mmap_next;
    memcpy(child->sigactions, current->sigactions,
           sizeof(child->sigactions));
    for (int i = 0; i < ZEROS_MAX_FDS; i++) {
        if (current->fds[i] != NULL) {
            child->fds[i] = current->fds[i];
            child->fd_flags[i] = current->fd_flags[i];
            file_get(child->fds[i]);
        }
    }
    child->user_tf = *r;
    child->user_tf.rax = 0;
    child->user_tf.int_no = 0;
    child->user_tf.err_code = 0;
    return child->pid;
}

int proc_exec(struct regs *r, const char *path,
              const char *const *argv, int argc)
{
    if (current == NULL || !current->is_user) {
        return -ZE_INVAL;
    }
    struct vfs_node *node = NULL;
    int rc = vfs_lookup(current->cwd, path, &node);
    if (rc != 0) {
        return rc;
    }
    if (node->type != ZDT_FILE) {
        return (node->type == ZDT_DIR) ? -ZE_ISDIR : -ZE_NOEXEC;
    }
    uint64_t as = vmm_create_as();
    if (as == 0) {
        return -ZE_NOMEM;
    }
    uint64_t entry = 0;
    uint64_t brk = 0;
    if (elf_load(as, node->data, node->size, &entry, &brk) != 0) {
        vmm_destroy_as(as);
        return -ZE_NOEXEC;
    }
    uint64_t argv_va = 0;
    uint64_t rsp = 0;
    int out_argc = 0;
    rc = setup_argv(as, argv, argc, &rsp, &argv_va, &out_argc);
    if (rc != 0) {
        vmm_destroy_as(as);
        return rc;
    }

    uint64_t old_as = current->cr3;
    current->cr3 = as;
    if (vmm_switch_as(as) != VMM_OK) {
        current->cr3 = old_as;
        vmm_destroy_as(as);
        return -ZE_NOMEM;
    }
    if (old_as != 0 && old_as != vmm_kernel_pml4()) {
        vmm_destroy_as(old_as);
    }
    for (int i = 0; i < ZEROS_MAX_FDS; i++) {
        if (current->fds[i] != NULL &&
            (current->fd_flags[i] & ZFD_CLOEXEC)) {
            file_put(current->fds[i]);
            current->fds[i] = NULL;
            current->fd_flags[i] = 0;
        }
    }
    current->brk_start = brk;
    current->brk_cur = brk;
    current->mmap_next = ZEROS_USER_MMAP_BASE;
    current->pending_signals = 0;
    current->blocked_signals = 0;
    current->in_signal_handler = 0;
    for (int sig = 1; sig < ZNSIG; sig++) {
        if (current->sigactions[sig].handler > ZSIG_IGN) {
            memset(&current->sigactions[sig], 0,
                   sizeof(current->sigactions[sig]));
        }
    }

    const char *base = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/') {
            base = p + 1;
        }
    }
    if (*base == '\0') {
        base = path;
    }
    copy_name(current->name, base, sizeof(current->name));

    struct regs tf;
    memset(&tf, 0, sizeof(tf));
    tf.rip = entry;
    tf.cs = ZEROS_USER_CS;
    tf.rflags = ZEROS_USER_RFLAGS;
    tf.rsp = rsp;
    tf.ss = ZEROS_USER_DS;
    tf.rdi = (uint64_t)out_argc;
    tf.rsi = argv_va;
    *r = tf;
    return 0;
}

int proc_waitpid(int pid, int *status, int options)
{
    if (pid == (-2147483647 - 1) ||
        (options & ~(ZWNOHANG | ZWUNTRACED)) != 0) {
        return -ZE_INVAL;
    }
    for (;;) {
        uint64_t flags;
        __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
        if (proc_signal_pending()) {
            if (flags & (1ULL << 9)) {
                __asm__ volatile("sti" ::: "memory");
            }
            return -ZE_INTR;
        }
        struct task *child = NULL;
        int match_exists = 0;
        for (int i = 1; i < MAX_TASKS; i++) {
            struct task *t = &tasks[i];
            if (t->state == TASK_UNUSED || t->ppid != current->pid) {
                continue;
            }
            if (!waitpid_matches(pid, t)) {
                continue;
            }
            match_exists = 1;
            if (t->state == TASK_STOPPED && (options & ZWUNTRACED)) {
                int cpid = t->pid;
                if (status != NULL) {
                    *status = (t->stop_signal << 8) | 0x7f;
                }
                if (flags & (1ULL << 9)) {
                    __asm__ volatile("sti" ::: "memory");
                }
                return cpid;
            }
            if (t->state == TASK_ZOMBIE) {
                child = t;
                break;
            }
        }
        if (child != NULL) {
            int cpid = child->pid;
            int code = child->exit_code;
            release_task_resources(child);
            memset(child, 0, sizeof(*child));
            if (status != NULL) {
                *status = code;
            }
            if (flags & (1ULL << 9)) {
                __asm__ volatile("sti" ::: "memory");
            }
            return cpid;
        }
        if (!match_exists) {
            if (flags & (1ULL << 9)) {
                __asm__ volatile("sti" ::: "memory");
            }
            return -ZE_CHILD;
        }
        if (options & ZWNOHANG) {
            if (flags & (1ULL << 9)) {
                __asm__ volatile("sti" ::: "memory");
            }
            return 0;
        }
        current->wake_tick = 0;
        current->wait_pid = pid;
        current->state = TASK_SLEEPING;
        schedule();
        current->wait_pid = 0;
        __asm__ volatile("sti" ::: "memory");
    }
}

int proc_getpid(void)
{
    return current ? current->pid : -1;
}

int proc_getppid(void)
{
    return current ? current->ppid : -1;
}

int proc_getuid(void)
{
    return current ? (int)current->uid : 0;
}

int proc_setuid(unsigned int uid)
{
    if (current == NULL || !current->is_user) {
        return -ZE_INVAL;
    }
    if (current->uid != 0) {
        return uid == current->uid ? 0 : -ZE_PERM;
    }
    if (uid > 65535u) {
        return -ZE_INVAL;
    }
    current->uid = uid;
    return 0;
}

static int process_control_visible(const struct task *t)
{
    return t != NULL && (t == current || current->pid == 1 ||
                         t->ppid == current->pid ||
                         t->sid == current->sid);
}

int proc_getpgid(int pid)
{
    struct task *t = (pid == 0) ? current : find_task(pid);
    if (!process_control_visible(t) || t->state == TASK_ZOMBIE) {
        return -ZE_SRCH;
    }
    return t->pgid;
}

int proc_tcgetpgrp(int fd)
{
    struct file *f = proc_fd_get(fd);
    if (f == NULL || f->type != FILE_TYPE_CONSOLE) {
        return -ZE_NOTTY;
    }
    if (console_sid < 0 || current->sid != console_sid) {
        return -ZE_NOTTY;
    }
    return console_fg_pgid;
}

int proc_tcsetpgrp(int fd, int pgid)
{
    struct file *f = proc_fd_get(fd);
    if (f == NULL || f->type != FILE_TYPE_CONSOLE) {
        return -ZE_NOTTY;
    }
    if (console_sid < 0 || current->sid != console_sid) {
        return -ZE_NOTTY;
    }
    for (int i = 1; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (t->state != TASK_UNUSED && t->state != TASK_ZOMBIE &&
            t->sid == console_sid && t->pgid == pgid) {
            console_fg_pgid = pgid;
            return 0;
        }
    }
    return -ZE_SRCH;
}

int proc_setpgid(int pid, int pgid)
{
    struct task *t = (pid == 0) ? current : find_task(pid);
    if (t == NULL || (t != current && t->ppid != current->pid) ||
        t->sid != current->sid || t->state == TASK_ZOMBIE) {
        return -ZE_PERM;
    }
    if (pgid == 0) {
        pgid = t->pid;
    }
    if (pgid != t->pid) {
        struct task *group = find_task(pgid);
        if (group == NULL || group->state == TASK_ZOMBIE ||
            group->sid != t->sid ||
            (group->pgid != pgid && group != t)) {
            return -ZE_PERM;
        }
    }
    t->pgid = pgid;
    return 0;
}

int proc_setsid(void)
{
    if (current == NULL || current->pid == 0 || current->pgid == current->pid) {
        return -ZE_PERM;
    }
    int old_sid = current->sid;
    current->sid = current->pid;
    current->pgid = current->pid;
    if (old_sid == 0 || console_sid < 0) {
        console_sid = current->sid;
        console_fg_pgid = current->pgid;
    }
    return current->sid;
}

int proc_console_user_claimed(void)
{
    return console_sid >= 0;
}

int proc_sigaction(int sig, const struct zeros_sigaction *action,
                   struct zeros_sigaction *old_action)
{
    if (current == NULL || !current->is_user || sig <= 0 || sig >= ZNSIG ||
        sig == 9 || sig == 19) {
        return -ZE_INVAL;
    }
    if (action != NULL && (action->flags != 0 ||
                           (action->mask & 3ULL) != 0)) {
        return -ZE_INVAL;
    }
    if (action != NULL && action->handler > ZSIG_IGN) {
        uint64_t pa = 0, flags = 0;
        if (action->restorer < ZEROS_USER_BASE ||
            action->restorer >= ZEROS_USER_TOP ||
            vmm_lookup_as(current->cr3, action->handler, &pa, &flags) != VMM_OK ||
            !(flags & VMM_PAGE_USER) || (flags & VMM_PAGE_NX) ||
            vmm_lookup_as(current->cr3, action->restorer, &pa, &flags) != VMM_OK ||
            !(flags & VMM_PAGE_USER) || (flags & VMM_PAGE_NX)) {
            return -ZE_FAULT;
        }
    } else if (action != NULL && action->restorer != 0) {
        return -ZE_INVAL;
    }
    if (old_action != NULL) {
        *old_action = current->sigactions[sig];
    }
    if (action != NULL) {
        current->sigactions[sig] = *action;
        current->sigactions[sig].mask &= ~((1ULL << ZSIGKILL) |
                                           (1ULL << ZSIGSTOP));
    }
    return 0;
}

static void queue_signal(struct task *t, int sig)
{
    uint64_t bit = 1ULL << sig;
    if (sig == ZSIGCONT) {
        t->pending_signals &= ~((1ULL << ZSIGSTOP) | (1ULL << ZSIGTSTP));
        if (t->state == TASK_STOPPED) {
            t->state = TASK_RUNNABLE;
        }
    } else if (sig == ZSIGSTOP || sig == ZSIGTSTP) {
        t->pending_signals &= ~(1ULL << ZSIGCONT);
    }
    if (t->sigactions[sig].handler == ZSIG_IGN) {
        return;
    }
    t->pending_signals |= bit;
    if (t->state == TASK_SLEEPING && (t->blocked_signals & bit) == 0) {
        t->wait_channel = NULL;
        t->wake_tick = 0;
        t->state = TASK_RUNNABLE;
    }
}

void proc_terminal_signal(int sig)
{
    if (console_sid < 0 || console_fg_pgid < 0 || sig <= 0 || sig >= ZNSIG) {
        return;
    }
    for (int i = 1; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (t->state != TASK_UNUSED && t->state != TASK_ZOMBIE &&
            t->sid == console_sid && t->pgid == console_fg_pgid) {
            queue_signal(t, sig);
        }
    }
}

int proc_kill(int pid, int sig)
{
    if (current == NULL || !current->is_user || sig < 0 ||
        sig >= ZNSIG) {
        return -ZE_INVAL;
    }
    int found = 0;
    int forbidden = 0;
    int root = current->uid == 0;
    if (pid > 0) {
        struct task *t = find_task(pid);
        if (!process_control_visible(t) || t->pid == 0) {
            return -ZE_PERM;
        }
        if (!root && t->uid != current->uid) {
            return -ZE_PERM;
        }
        if (t->state == TASK_ZOMBIE) {
            return sig == 0 ? 0 : -ZE_SRCH;
        }
        found = 1;
        if (sig != 0) {
            queue_signal(t, sig);
        }
    } else {
        if (pid == (-2147483647 - 1)) {
            return -ZE_INVAL;
        }
        int pgid = (pid == 0) ? current->pgid : -pid;
        for (int i = 1; i < MAX_TASKS; i++) {
            struct task *t = &tasks[i];
            if (t->state == TASK_UNUSED || t->state == TASK_ZOMBIE ||
                t->pgid != pgid || !process_control_visible(t)) {
                continue;
            }
            if (!root && t->uid != current->uid) {
                forbidden = 1;
                continue;
            }
            found = 1;
            if (sig != 0) {
                queue_signal(t, sig);
            }
        }
    }
    if (found) {
        return 0;
    }
    return forbidden ? -ZE_PERM : -ZE_SRCH;
}

int proc_signal_pending(void)
{
    if (current == NULL) {
        return 0;
    }
    return (current->pending_signals & ~current->blocked_signals) != 0;
}

void proc_deliver_signal(struct regs *r)
{
    if (current == NULL || !current->is_user || r == NULL ||
        current->in_signal_handler) {
        return;
    }
    uint64_t ready = current->pending_signals & ~current->blocked_signals;
    while (ready != 0) {
        int sig = __builtin_ctzll(ready);
        uint64_t bit = 1ULL << sig;
        current->pending_signals &= ~bit;
        struct zeros_sigaction *act = &current->sigactions[sig];
        if (act->handler == ZSIG_IGN) {
            ready = current->pending_signals & ~current->blocked_signals;
            continue;
        }
        if (sig == ZSIGCONT && act->handler == ZSIG_DFL) {
            ready = current->pending_signals & ~current->blocked_signals;
            continue;
        }
        if ((sig == ZSIGSTOP || sig == ZSIGTSTP) && act->handler == ZSIG_DFL) {
            current->stop_signal = sig;
            current->state = TASK_STOPPED;
            wake_parent(current);
            schedule();
            ready = current->pending_signals & ~current->blocked_signals;
            continue;
        }
        if (act->handler == ZSIG_DFL) {
            terminate_current(128 + sig);
        }

        uint64_t rsp = (r->rsp & ~15ULL) - 8ULL;
        uint64_t restorer = act->restorer;
        if (rsp < ZEROS_USER_BASE || copy_to_user(rsp, &restorer,
                                                  sizeof(restorer)) != 0) {
            terminate_current(128 + sig);
        }
        current->saved_signal_regs = *r;
        current->saved_signal_mask = current->blocked_signals;
        current->in_signal_handler = 1;
        current->blocked_signals |= act->mask | bit;
        r->rip = act->handler;
        r->rsp = rsp;
        r->rdi = (uint64_t)sig;
        r->rax = 0;
        return;
    }
}

int proc_sigreturn(struct regs *r)
{
    if (current == NULL || !current->is_user || r == NULL ||
        !current->in_signal_handler) {
        return -ZE_INVAL;
    }
    *r = current->saved_signal_regs;
    current->blocked_signals = current->saved_signal_mask;
    current->in_signal_handler = 0;
    return 0;
}

void proc_yield(void)
{
    __asm__ volatile("cli" ::: "memory");
    schedule();
    __asm__ volatile("sti" ::: "memory");
}

uint32_t proc_sleep_ms_to_ticks(uint32_t ms)
{
    if (ms == 0) {
        return 0;
    }
    uint64_t ticks = ((uint64_t)ms * TIMER_HZ + 999ULL) / 1000ULL;
    if (ticks == 0) {
        ticks = 1;
    }
    if (ticks > 0x7FFFFFFFULL) {
        ticks = 0x7FFFFFFFULL;
    }
    return (uint32_t)ticks;
}

void proc_sleep(uint32_t ms)
{
    uint32_t wait_ticks = proc_sleep_ms_to_ticks(ms);
    if (wait_ticks == 0) {
        proc_yield();
        return;
    }
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    if (proc_signal_pending()) {
        if (flags & (1ULL << 9)) {
            __asm__ volatile("sti" ::: "memory");
        }
        return;
    }
    current->wake_tick = timer_ticks() + wait_ticks;
    current->state = TASK_SLEEPING;
    schedule();
    current->wake_tick = 0;
    __asm__ volatile("sti" ::: "memory");
}

static void unmap_free_range(uint64_t as, uint64_t start, uint64_t end)
{
    for (uint64_t va = start; va < end; va += VMM_PAGE_SIZE) {
        uint64_t pa = 0;
        if (vmm_lookup_as(as, va, &pa, NULL) == VMM_OK) {
            if (vmm_unmap_as(as, va) == VMM_OK) {
                pmm_free_page(pa & VMM_ADDR_MASK);
            }
        }
    }
}

static int map_zero_page(uint64_t as, uint64_t va, uint64_t flags)
{
    uint64_t pa = pmm_alloc_page();
    if (pa == 0) {
        return -1;
    }
    memset((void *)(uintptr_t)pa, 0, VMM_PAGE_SIZE);
    if (vmm_map_as(as, va, pa, flags) != VMM_OK) {
        pmm_free_page(pa);
        return -1;
    }
    return 0;
}

int64_t proc_brk(int64_t addr)
{
    if (current == NULL || !current->is_user) {
        return -ZE_INVAL;
    }
    if (addr == 0) {
        return (int64_t)current->brk_cur;
    }
    if (addr < 0 || (uint64_t)addr < current->brk_start) {
        return -ZE_INVAL;
    }
    uint64_t new_cur = align_up_u64((uint64_t)addr, VMM_PAGE_SIZE);
    uint64_t stack_bottom =
        ZEROS_USER_STACK_TOP -
        (uint64_t)ZEROS_USER_STACK_PAGES * VMM_PAGE_SIZE;
    if (new_cur >= stack_bottom || new_cur >= ZEROS_USER_MMAP_BASE) {
        return -ZE_NOMEM;
    }
    if (new_cur > current->brk_cur) {
        uint64_t start = current->brk_cur;
        for (uint64_t va = start; va < new_cur; va += VMM_PAGE_SIZE) {
            if (map_zero_page(current->cr3, va,
                              VMM_USER_RW | VMM_PAGE_NX) != 0) {
                unmap_free_range(current->cr3, start, va);
                return -ZE_NOMEM;
            }
        }
        current->brk_cur = new_cur;
    } else if (new_cur < current->brk_cur) {
        unmap_free_range(current->cr3, new_cur, current->brk_cur);
        current->brk_cur = new_cur;
    }
    return (int64_t)current->brk_cur;
}

int64_t proc_mmap(uint64_t addr, uint64_t len, int prot, int flags)
{
    (void)addr;
    (void)flags;
    if (current == NULL || !current->is_user || len == 0) {
        return -ZE_INVAL;
    }
    uint64_t size = align_up_u64(len, VMM_PAGE_SIZE);
    if (size < len || size == 0) {
        return -ZE_INVAL;
    }
    uint64_t start = current->mmap_next;
    if (start + size < start || start + size >= ZEROS_USER_TOP) {
        return -ZE_NOMEM;
    }
    uint64_t perm = VMM_PAGE_USER;
    if (prot & ZPROT_WRITE) {
        perm |= VMM_PAGE_WRITE;
    }
    if (!(prot & ZPROT_EXEC)) {
        perm |= VMM_PAGE_NX;
    }
    for (uint64_t va = start; va < start + size; va += VMM_PAGE_SIZE) {
        if (map_zero_page(current->cr3, va, perm) != 0) {
            unmap_free_range(current->cr3, start, va);
            return -ZE_NOMEM;
        }
    }
    current->mmap_next = start + size;
    return (int64_t)start;
}

int64_t proc_munmap(uint64_t addr, uint64_t len)
{
    if (current == NULL || !current->is_user || len == 0 ||
        (addr & (VMM_PAGE_SIZE - 1)) != 0 || addr < ZEROS_USER_BASE ||
        addr >= ZEROS_USER_TOP) {
        return -ZE_INVAL;
    }
    uint64_t size = align_up_u64(len, VMM_PAGE_SIZE);
    if (size < len || addr + size < addr || addr + size > ZEROS_USER_TOP) {
        return -ZE_INVAL;
    }
    unmap_free_range(current->cr3, addr, addr + size);
    return 0;
}

struct file *proc_fd_get(int fd)
{
    if (current == NULL || fd < 0 || fd >= ZEROS_MAX_FDS) {
        return NULL;
    }
    return current->fds[fd];
}

int proc_fd_install(struct file *f)
{
    if (current == NULL || f == NULL) {
        return -ZE_INVAL;
    }
    for (int i = 0; i < ZEROS_MAX_FDS; i++) {
        if (current->fds[i] == NULL) {
            current->fds[i] = f;
            current->fd_flags[i] = 0;
            return i;
        }
    }
    return -ZE_MFILE;
}

int proc_fd_close(int fd)
{
    if (current == NULL || fd < 0 || fd >= ZEROS_MAX_FDS ||
        current->fds[fd] == NULL) {
        return -ZE_BADF;
    }
    file_put(current->fds[fd]);
    current->fds[fd] = NULL;
    current->fd_flags[fd] = 0;
    return 0;
}

int proc_fd_dup(int fd, int minimum)
{
    struct file *f = proc_fd_get(fd);
    if (f == NULL) {
        return -ZE_BADF;
    }
    if (minimum < 0 || minimum >= ZEROS_MAX_FDS) {
        return -ZE_INVAL;
    }
    for (int i = minimum; i < ZEROS_MAX_FDS; i++) {
        if (current->fds[i] == NULL) {
            file_get(f);
            current->fds[i] = f;
            current->fd_flags[i] = 0;
            return i;
        }
    }
    return -ZE_MFILE;
}

int proc_fd_dup2(int oldfd, int newfd)
{
    struct file *f = proc_fd_get(oldfd);
    if (f == NULL) {
        return -ZE_BADF;
    }
    if (newfd < 0 || newfd >= ZEROS_MAX_FDS) {
        return -ZE_BADF;
    }
    if (oldfd == newfd) {
        return newfd;
    }
    if (current->fds[newfd] != NULL) {
        file_put(current->fds[newfd]);
    }
    file_get(f);
    current->fds[newfd] = f;
    current->fd_flags[newfd] = 0;
    return newfd;
}

int proc_fd_fcntl(int fd, int command, long argument)
{
    struct file *f = proc_fd_get(fd);
    if (f == NULL) {
        return -ZE_BADF;
    }
    switch (command) {
    case ZFC_DUPFD:
        if (argument < 0 || argument >= ZEROS_MAX_FDS) {
            return -ZE_INVAL;
        }
        return proc_fd_dup(fd, (int)argument);
    case ZFC_GETFD:
        return (int)current->fd_flags[fd];
    case ZFC_SETFD:
        if (argument & ~ZFD_CLOEXEC) {
            return -ZE_INVAL;
        }
        current->fd_flags[fd] = (uint32_t)argument;
        return 0;
    case ZFC_GETFL:
        return f->flags;
    case ZFC_SETFL:
        if (argument & ~(ZO_APPEND | ZO_NONBLOCK)) {
            return -ZE_INVAL;
        }
        f->flags = (f->flags & ~(ZO_APPEND | ZO_NONBLOCK)) | (int)argument;
        return 0;
    default:
        return -ZE_INVAL;
    }
}

int proc_block_on(const void *channel)
{
    if (current == NULL || channel == NULL) {
        return 0;
    }
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    if (proc_signal_pending()) {
        if (flags & (1ULL << 9)) {
            __asm__ volatile("sti" ::: "memory");
        }
        return -ZE_INTR;
    }
    current->wake_tick = 0;
    current->wait_channel = channel;
    current->state = TASK_SLEEPING;
    schedule();
    current->wait_channel = NULL;
    __asm__ volatile("sti" ::: "memory");
    return proc_signal_pending() ? -ZE_INTR : 0;
}

void proc_wake_channel(const void *channel)
{
    if (channel == NULL) {
        return;
    }
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (t->state == TASK_SLEEPING && t->wait_channel == channel) {
            t->wait_channel = NULL;
            t->state = TASK_RUNNABLE;
        }
    }
    if (flags & (1ULL << 9)) {
        __asm__ volatile("sti" ::: "memory");
    }
}

int proc_node_referenced(const struct vfs_node *node)
{
    if (node == NULL) {
        return 0;
    }
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED) {
            continue;
        }
        for (int fd = 0; fd < ZEROS_MAX_FDS; fd++) {
            struct file *f = tasks[i].fds[fd];
            if (f != NULL && f->type == FILE_TYPE_NODE && f->node == node) {
                return 1;
            }
        }
    }
    return 0;
}

struct vfs_node *proc_cwd_node(void)
{
    if (current != NULL && current->cwd != NULL) {
        return current->cwd;
    }
    return vfs_root();
}

int proc_chdir_node(struct vfs_node *node)
{
    if (current == NULL || node == NULL || node->type != ZDT_DIR) {
        return -ZE_NOTDIR;
    }
    current->cwd = node;
    return 0;
}

void sched_timer_tick(void)
{
    uint32_t now = timer_ticks();
    for (int i = 1; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (t->state == TASK_SLEEPING && t->wake_tick != 0 &&
            (int32_t)(now - t->wake_tick) >= 0) {
            t->wake_tick = 0;
            t->state = TASK_RUNNABLE;
        }
    }
    if (current != NULL && current->is_user &&
        current->state == TASK_RUNNING) {
        current->quantum++;
        if (current->quantum >= TIME_SLICE_TICKS) {
            need_resched = 1;
        }
    }
}

void sched_on_irq(struct regs *r)
{
    if (need_resched && current != NULL && current->is_user &&
        (r->cs & 3) == 3) {
        need_resched = 0;
        schedule();
    }
    if (current != NULL && current->is_user && (r->cs & 3) == 3) {
        proc_deliver_signal(r);
    }
}

static const char *state_name(enum task_state st)
{
    switch (st) {
    case TASK_RUNNABLE: return "run";
    case TASK_RUNNING:  return "cur";
    case TASK_SLEEPING: return "slp";
    case TASK_STOPPED:  return "stp";
    case TASK_ZOMBIE:   return "zmb";
    default:            return "---";
    }
}

void proc_list(void)
{
    kprintf("proc: pid / ppid / state / name\n");
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (t->state == TASK_UNUSED) {
            continue;
        }
        kprintf("pid=%d ppid=%d state=%s name=%s%s\n", t->pid, t->ppid,
                state_name(t->state), t->name,
                (t == current) ? " *" : "");
    }
}
