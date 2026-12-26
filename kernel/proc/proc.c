/*
 * Zerox processes and round-robin scheduler.
 *
 * Task 0 is the kernel shell and runs on the boot stack. Ring-3 tasks have a
 * private PML4 (vmm_create_as) and a 16 KiB kernel stack. Context switches
 * always happen in ring 0 with interrupts disabled; swtch() saves the kernel
 * context and the CPU returns to user mode via iretq from the saved trap
 * frame. Timer IRQs preempt ring-3 tasks only.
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
#include <zeros/abi.h>
#include <zeros/syscall.h>

#define MAX_TASKS 32
#define TIME_SLICE_TICKS 2

enum task_state {
    TASK_UNUSED = 0,
    TASK_RUNNABLE,
    TASK_RUNNING,
    TASK_SLEEPING,
    TASK_ZOMBIE
};

struct task {
    int pid;
    int ppid;
    enum task_state state;
    int is_user;
    int exit_code;
    int quantum;
    uint32_t wake_tick;
    uint64_t cr3;
    uint8_t *kstack_base;
    uint64_t kstack_top;
    struct context ctx;
    struct regs user_tf;
    uint64_t brk_start;
    uint64_t brk_cur;
    uint64_t mmap_next;
    char name[16];
};

extern const uint8_t zeros_user_init_elf[];
extern const size_t zeros_user_init_len;
extern const uint8_t zeros_user_child_elf[];
extern const size_t zeros_user_child_len;
extern uint8_t stack_top[];

static struct task tasks[MAX_TASKS];
static struct task *current;
static int next_pid = 1;
static volatile int need_resched;

static uint64_t align_down_u64(uint64_t v, uint64_t a)
{
    return v & ~(a - 1);
}

static uint64_t align_up_u64(uint64_t v, uint64_t a)
{
    return (v + a - 1) & ~(a - 1);
}

const uint8_t *proc_lookup_program(const char *name, size_t *len)
{
    if (name == NULL) {
        return NULL;
    }
    /* Accept "init", "/init" and "/bin/init" spellings for built-ins. */
    if (name[0] == '/') {
        name++;
        if (name[0] == 'b' && name[1] == 'i' && name[2] == 'n' &&
            name[3] == '/') {
            name += 4;
        }
    }
    if (strcmp(name, "init") == 0) {
        if (len) *len = zeros_user_init_len;
        return zeros_user_init_elf;
    }
    if (strcmp(name, "child") == 0) {
        if (len) *len = zeros_user_child_len;
        return zeros_user_child_elf;
    }
    return NULL;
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

void proc_init(void)
{
    memset(tasks, 0, sizeof(tasks));
    current = &tasks[0];
    current->pid = 0;
    current->ppid = 0;
    current->state = TASK_RUNNING;
    current->is_user = 0;
    current->cr3 = vmm_kernel_pml4();
    current->kstack_top = (uint64_t)(uintptr_t)stack_top;
    strncpy(current->name, "kshell", sizeof(current->name) - 1);
    next_pid = 1;
    need_resched = 0;
    gdt_set_kernel_stack(current->kstack_top);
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
    t->state = TASK_RUNNABLE;
    t->is_user = 1;
    t->cr3 = cr3;
    t->kstack_base = kstack;
    t->kstack_top = align_down_u64((uint64_t)(uintptr_t)(kstack + TASK_KSTACK_SIZE), 16);
    copy_name(t->name, name, sizeof(t->name));
    t->ctx.ra = (uint64_t)(uintptr_t)task_launch;
    t->ctx.rsp = t->kstack_top - 8;
    t->mmap_next = ZEROS_USER_MMAP_BASE;
    return t;
}

int proc_spawn(const uint8_t *elf, size_t len, const char *name)
{
    if (elf == NULL || len == 0) {
        return -ZE_INVAL;
    }
    if (alloc_slot() == NULL) {
        return -ZE_AGAIN;
    }
    uint8_t *kstack = kmalloc(TASK_KSTACK_SIZE);
    if (kstack == NULL) {
        return -ZE_NOMEM;
    }
    uint64_t as = vmm_create_as();
    if (as == 0) {
        kfree(kstack);
        return -ZE_NOMEM;
    }
    uint64_t entry = 0;
    uint64_t brk = 0;
    if (elf_load(as, elf, len, &entry, &brk) != 0) {
        vmm_destroy_as(as);
        kfree(kstack);
        return -ZE_INVAL;
    }
    struct task *t = prepare_task_slot(name, as, kstack);
    if (t == NULL) {
        vmm_destroy_as(as);
        kfree(kstack);
        return -ZE_AGAIN;
    }
    t->brk_start = brk;
    t->brk_cur = brk;
    setup_initial_tf(t, entry, ZEROS_USER_STACK_TOP - 16);
    return t->pid;
}

int proc_spawn_builtin(const char *name)
{
    size_t len = 0;
    const uint8_t *elf = proc_lookup_program(name, &len);
    if (elf == NULL) {
        return -ZE_NOENT;
    }
    return proc_spawn(elf, len, name);
}

static void task_launch(void)
{
    struct task *t = current;
    task_enter_user(&t->user_tf);
    for (;;) {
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
        return;
    }
}

static void wake_parent(struct task *child)
{
    struct task *parent = find_task(child->ppid);
    if (parent != NULL && parent->state == TASK_SLEEPING &&
        parent->wake_tick == 0) {
        parent->state = TASK_RUNNABLE;
    }
}

static void terminate_current(int code) __attribute__((noreturn));

static void terminate_current(int code)
{
    __asm__ volatile("cli" ::: "memory");
    struct task *t = current;
    if (t == NULL || t->pid == 0) {
        kpanic("attempted to terminate kernel shell task");
    }
    /* Orphaned children are re-parented to the kernel shell (pid 0). */
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_UNUSED && tasks[i].pid != t->pid &&
            tasks[i].ppid == t->pid) {
            tasks[i].ppid = 0;
        }
    }
    t->exit_code = code;
    t->state = TASK_ZOMBIE;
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
    child->brk_start = current->brk_start;
    child->brk_cur = current->brk_cur;
    child->mmap_next = current->mmap_next;
    child->user_tf = *r;
    child->user_tf.rax = 0;
    child->user_tf.int_no = 0;
    child->user_tf.err_code = 0;
    return child->pid;
}

int proc_exec(struct regs *r, const char *name)
{
    if (current == NULL || !current->is_user) {
        return -ZE_INVAL;
    }
    size_t len = 0;
    const uint8_t *elf = proc_lookup_program(name, &len);
    if (elf == NULL) {
        return -ZE_NOENT;
    }
    uint64_t as = vmm_create_as();
    if (as == 0) {
        return -ZE_NOMEM;
    }
    uint64_t entry = 0;
    uint64_t brk = 0;
    if (elf_load(as, elf, len, &entry, &brk) != 0) {
        vmm_destroy_as(as);
        return -ZE_INVAL;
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
    current->brk_start = brk;
    current->brk_cur = brk;
    current->mmap_next = ZEROS_USER_MMAP_BASE;
    copy_name(current->name, name, sizeof(current->name));
    struct regs tf;
    memset(&tf, 0, sizeof(tf));
    tf.rip = entry;
    tf.cs = ZEROS_USER_CS;
    tf.rflags = ZEROS_USER_RFLAGS;
    tf.rsp = ZEROS_USER_STACK_TOP - 16;
    tf.ss = ZEROS_USER_DS;
    *r = tf;
    return 0;
}

int proc_waitpid(int pid, int *status)
{
    for (;;) {
        struct task *child = NULL;
        int match_exists = 0;
        for (int i = 1; i < MAX_TASKS; i++) {
            struct task *t = &tasks[i];
            if (t->state == TASK_UNUSED || t->ppid != current->pid) {
                continue;
            }
            if (pid > 0 && t->pid != pid) {
                continue;
            }
            match_exists = 1;
            if (t->state == TASK_ZOMBIE) {
                child = t;
                break;
            }
        }
        if (child != NULL) {
            int cpid = child->pid;
            int code = child->exit_code;
            if (child->kstack_base != NULL) {
                kfree(child->kstack_base);
                child->kstack_base = NULL;
            }
            if (child->cr3 != 0 && child->cr3 != vmm_kernel_pml4()) {
                vmm_destroy_as(child->cr3);
                child->cr3 = 0;
            }
            memset(child, 0, sizeof(*child));
            if (status != NULL) {
                *status = code;
            }
            return cpid;
        }
        if (!match_exists) {
            return -ZE_CHILD;
        }
        __asm__ volatile("cli" ::: "memory");
        current->wake_tick = 0;
        current->state = TASK_SLEEPING;
        schedule();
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

void proc_yield(void)
{
    __asm__ volatile("cli" ::: "memory");
    schedule();
    __asm__ volatile("sti" ::: "memory");
}

void proc_sleep(uint32_t ms)
{
    if (ms == 0) {
        proc_yield();
        return;
    }
    uint32_t wait_ticks = (ms * TIMER_HZ + 999u) / 1000u;
    if (wait_ticks == 0) {
        wait_ticks = 1;
    }
    __asm__ volatile("cli" ::: "memory");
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
}

static const char *state_name(enum task_state st)
{
    switch (st) {
    case TASK_RUNNABLE: return "run";
    case TASK_RUNNING:  return "cur";
    case TASK_SLEEPING: return "slp";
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
