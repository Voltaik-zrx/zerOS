/*
 * Zerox int 0x80 syscall layer and checked user-memory copies.
 *
 * User addresses live in the current task's private PML4 slots 1..255. The
 * kernel identity-maps physical memory, so a translated user page can be
 * copied through its physical address after verifying the USER (and WRITE)
 * permission bits in the active page tables.
 */

#include "proc_internal.h"
#include <zerox/vmm.h>
#include <zerox/console.h>
#include <zerox/keyboard.h>
#include <zerox/serial.h>
#include <zerox/timer.h>
#include <zerox/string.h>
#include <zerox/kprintf.h>
#include <zeros/abi.h>
#include <zeros/syscall.h>

static int lookup_user_page(uint64_t page, uint64_t *phys, uint64_t *flags,
                            int write)
{
    if (page < ZEROS_USER_BASE || page >= ZEROS_USER_TOP ||
        (page & (VMM_PAGE_SIZE - 1)) != 0) {
        return -1;
    }
    if (vmm_lookup(page, phys, flags) != VMM_OK) {
        return -1;
    }
    if (!(*flags & VMM_PAGE_USER) || (*flags & VMM_PAGE_HUGE)) {
        return -1;
    }
    if (write && !(*flags & VMM_PAGE_WRITE)) {
        return -1;
    }
    return 0;
}

int copy_from_user(void *dst, uint64_t uaddr, size_t n)
{
    if (n == 0) {
        return 0;
    }
    if (uaddr < ZEROS_USER_BASE || uaddr >= ZEROS_USER_TOP ||
        n > ZEROS_USER_TOP - uaddr) {
        return -1;
    }
    uint8_t *d = (uint8_t *)dst;
    size_t done = 0;
    while (done < n) {
        uint64_t a = uaddr + done;
        uint64_t page = a & ~(VMM_PAGE_SIZE - 1);
        size_t off = (size_t)(a & (VMM_PAGE_SIZE - 1));
        size_t chunk = VMM_PAGE_SIZE - off;
        if (chunk > n - done) {
            chunk = n - done;
        }
        uint64_t pa = 0;
        uint64_t flags = 0;
        if (lookup_user_page(page, &pa, &flags, 0) != 0) {
            return -1;
        }
        memcpy(d + done, (const void *)(uintptr_t)(pa + off), chunk);
        done += chunk;
    }
    return 0;
}

int copy_to_user(uint64_t uaddr, const void *src, size_t n)
{
    if (n == 0) {
        return 0;
    }
    if (uaddr < ZEROS_USER_BASE || uaddr >= ZEROS_USER_TOP ||
        n > ZEROS_USER_TOP - uaddr) {
        return -1;
    }
    const uint8_t *s = (const uint8_t *)src;
    size_t done = 0;
    while (done < n) {
        uint64_t a = uaddr + done;
        uint64_t page = a & ~(VMM_PAGE_SIZE - 1);
        size_t off = (size_t)(a & (VMM_PAGE_SIZE - 1));
        size_t chunk = VMM_PAGE_SIZE - off;
        if (chunk > n - done) {
            chunk = n - done;
        }
        uint64_t pa = 0;
        uint64_t flags = 0;
        if (lookup_user_page(page, &pa, &flags, 1) != 0) {
            return -1;
        }
        memcpy((void *)(uintptr_t)(pa + off), s + done, chunk);
        done += chunk;
    }
    return 0;
}

int copy_user_string(char *dst, uint64_t uaddr, size_t max)
{
    if (max == 0) {
        return -1;
    }
    for (size_t i = 0; i < max; i++) {
        char c;
        if (copy_from_user(&c, uaddr + i, 1) != 0) {
            return -1;
        }
        dst[i] = c;
        if (c == '\0') {
            return 0;
        }
    }
    dst[max - 1] = '\0';
    return -1;
}

static int64_t sys_write(int fd, uint64_t buf, size_t len)
{
    if (fd != 1 && fd != 2) {
        return -ZE_INVAL;
    }
    if (len == 0) {
        return 0;
    }
    char tmp[256];
    size_t done = 0;
    while (done < len) {
        size_t chunk = len - done;
        if (chunk > sizeof(tmp)) {
            chunk = sizeof(tmp);
        }
        if (copy_from_user(tmp, buf + done, chunk) != 0) {
            return -ZE_FAULT;
        }
        for (size_t i = 0; i < chunk; i++) {
            console_putc(tmp[i]);
        }
        done += chunk;
    }
    return (int64_t)done;
}

static int64_t sys_read(int fd, uint64_t buf, size_t len)
{
    if (fd != 0) {
        return -ZE_INVAL;
    }
    if (len == 0) {
        return 0;
    }
    char tmp[128];
    size_t got = 0;
    size_t limit = len < sizeof(tmp) ? len : sizeof(tmp);
    for (;;) {
        int c = keyboard_getchar();
        if (c < 0) {
            c = serial_getchar();
        }
        if (c < 0) {
            if (got > 0) {
                break;
            }
            __asm__ volatile("sti\n\thlt\n\tcli" ::: "memory");
            continue;
        }
        tmp[got++] = (char)c;
        if (got >= limit) {
            break;
        }
        /* Drain any immediately available bytes. */
        int more = keyboard_getchar();
        if (more < 0) {
            more = serial_getchar();
        }
        if (more < 0) {
            break;
        }
        tmp[got++] = (char)more;
        if (got >= limit) {
            break;
        }
    }
    if (copy_to_user(buf, tmp, got) != 0) {
        return -ZE_FAULT;
    }
    return (int64_t)got;
}

void syscall_dispatch(struct regs *r)
{
    int64_t nr = (int64_t)r->rax;
    uint64_t a1 = r->rdi;
    uint64_t a2 = r->rsi;
    uint64_t a3 = r->rdx;
    uint64_t a4 = r->r10;
    uint64_t a5 = r->r8;
    uint64_t a6 = r->r9;
    int64_t ret;

    switch (nr) {
    case SYS_EXIT:
        proc_exit((int)a1);
        ret = 0;
        break;
    case SYS_READ:
        ret = sys_read((int)a1, a2, (size_t)a3);
        break;
    case SYS_WRITE:
        ret = sys_write((int)a1, a2, (size_t)a3);
        break;
    case SYS_FORK:
        ret = proc_fork(r);
        break;
    case SYS_EXEC: {
        char name[64];
        if (copy_user_string(name, a1, sizeof(name)) != 0) {
            ret = -ZE_FAULT;
        } else {
            ret = proc_exec(r, name);
        }
        break;
    }
    case SYS_WAITPID: {
        int status = 0;
        int rc = proc_waitpid((int)a1, &status);
        if (rc >= 0 && a2 != 0) {
            if (copy_to_user(a2, &status, sizeof(status)) != 0) {
                ret = -ZE_FAULT;
            } else {
                ret = rc;
            }
        } else {
            ret = rc;
        }
        break;
    }
    case SYS_GETPID:
        ret = proc_getpid();
        break;
    case SYS_GETPPID:
        ret = proc_getppid();
        break;
    case SYS_YIELD:
        proc_yield();
        ret = 0;
        break;
    case SYS_SLEEP:
        proc_sleep((uint32_t)a1);
        ret = 0;
        break;
    case SYS_TICKS:
        ret = (int64_t)timer_ticks();
        break;
    case SYS_BRK:
        ret = proc_brk((int64_t)a1);
        break;
    case SYS_MMAP:
        ret = proc_mmap(a1, a2, (int)a3, (int)a4);
        break;
    case SYS_MUNMAP:
        ret = proc_munmap(a1, a2);
        break;
    default:
        (void)a5;
        (void)a6;
        ret = -ZE_NOSYS;
        break;
    }
    r->rax = (uint64_t)ret;
}
