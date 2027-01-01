/*
 * Zerox int 0x80 syscall layer, file descriptor operations and checked
 * user-memory copies.
 *
 * User addresses live in the current task's private PML4 slots 1..255. The
 * kernel identity-maps physical memory, so a translated user page can be
 * copied through its physical address after verifying the USER (and WRITE)
 * permission bits in the active page tables.
 */

#include "proc_internal.h"
#include <zerox/vmm.h>
#include <zerox/vfs.h>
#include <zerox/file.h>
#include <zerox/pipe.h>
#include <zerox/console.h>
#include <zerox/keyboard.h>
#include <zerox/serial.h>
#include <zerox/timer.h>
#include <zerox/string.h>
#include <zerox/kprintf.h>
#include <zerox/io.h>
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

static int64_t console_write_user(uint64_t buf, size_t len)
{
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

static int route_terminal_control(int c)
{
    if (c == 0x03) {
        proc_terminal_signal(ZSIGINT);
        return 1;
    }
    if (c == 0x1a) {
        proc_terminal_signal(ZSIGTSTP);
        return 1;
    }
    return 0;
}

static int64_t console_read_user(uint64_t buf, size_t len)
{
    if (len == 0) {
        return 0;
    }
    char tmp[128];
    size_t limit = len < sizeof(tmp) ? len : sizeof(tmp);
    size_t got = 0;
    for (;;) {
        if (proc_signal_pending()) {
            return -ZE_INTR;
        }
        int c = keyboard_getchar();
        if (c < 0) {
            c = serial_getchar();
        }
        if (route_terminal_control(c)) {
            continue;
        }
        if (c >= 0) {
            tmp[got++] = (char)c;
            while (got < limit) {
                int more = keyboard_getchar();
                if (more < 0) {
                    more = serial_getchar();
                }
                if (more < 0) {
                    break;
                }
                if (route_terminal_control(more)) {
                    continue;
                }
                tmp[got++] = (char)more;
            }
            break;
        }
        if (got > 0) {
            break;
        }
        /* Sleep instead of spinning in ring 0 so other user tasks run. */
        proc_sleep(10);
    }
    if (copy_to_user(buf, tmp, got) != 0) {
        return -ZE_FAULT;
    }
    return (int64_t)got;
}

static int64_t sys_read(int fd, uint64_t buf, size_t len)
{
    if (len == 0) {
        return 0;
    }
    struct file *f = proc_fd_get(fd);
    if (f == NULL || !file_readable(f)) {
        return -ZE_BADF;
    }
    if (f->type == FILE_TYPE_CONSOLE) {
        return console_read_user(buf, len);
    }
    if (f->type == FILE_TYPE_PIPE_READ) {
        return pipe_read_user(f, buf, len);
    }
    if (f->type != FILE_TYPE_NODE) {
        return -ZE_INVAL;
    }
    if (f->node->type == ZDT_DIR) {
        return -ZE_ISDIR;
    }

    char tmp[256];
    size_t done = 0;
    while (done < len) {
        size_t chunk = len - done;
        if (chunk > sizeof(tmp)) {
            chunk = sizeof(tmp);
        }
        int64_t n = vfs_read_node(f->node, f->offset, tmp, chunk);
        if (n < 0) {
            return n;
        }
        if (n == 0) {
            break;
        }
        if (copy_to_user(buf + done, tmp, (size_t)n) != 0) {
            return -ZE_FAULT;
        }
        f->offset += (uint64_t)n;
        done += (size_t)n;
        if ((size_t)n < chunk) {
            break;
        }
    }
    return (int64_t)done;
}

static int node_write_permitted(const struct vfs_node *node);

static int64_t sys_write(int fd, uint64_t buf, size_t len)
{
    if (len == 0) {
        return 0;
    }
    struct file *f = proc_fd_get(fd);
    if (f == NULL || !file_writable(f)) {
        return -ZE_BADF;
    }
    if (f->type == FILE_TYPE_CONSOLE) {
        return console_write_user(buf, len);
    }
    if (f->type == FILE_TYPE_PIPE_WRITE) {
        return pipe_write_user(f, buf, len);
    }
    if (f->type != FILE_TYPE_NODE) {
        return -ZE_INVAL;
    }
    if (f->node->type == ZDT_DIR) {
        return -ZE_ISDIR;
    }
    if (!node_write_permitted(f->node)) {
        return -ZE_PERM;
    }
    if (!f->node->writable) {
        return -ZE_ROFS;
    }
    char tmp[256];
    size_t done = 0;
    while (done < len) {
        size_t chunk = len - done;
        if (chunk > sizeof(tmp)) chunk = sizeof(tmp);
        if (copy_from_user(tmp, buf + done, chunk) != 0) return done ? (int64_t)done : -ZE_FAULT;
        uint64_t offset = (f->flags & ZO_APPEND) ? f->node->size : f->offset;
        int64_t n = vfs_write_node(f->node, offset, tmp, chunk);
        if (n < 0) return done ? (int64_t)done : n;
        f->offset = offset + (uint64_t)n;
        done += (size_t)n;
        if ((size_t)n < chunk) break;
    }
    return (int64_t)done;
}

static int create_path(const char *path, struct vfs_node **out)
{
    char parent_path[ZEROS_PATH_MAX];
    char name[ZEROS_NAME_MAX];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(parent_path) || path[len - 1] == '/') return -ZE_INVAL;
    size_t slash = len;
    while (slash > 0 && path[slash - 1] != '/') slash--;
    size_t name_len = len - slash;
    if (name_len == 0 || name_len >= sizeof(name)) return -ZE_NAMETOOLONG;
    memcpy(name, path + slash, name_len);
    name[name_len] = '\0';
    if (slash == 0) {
        strncpy(parent_path, ".", sizeof(parent_path));
    } else if (slash == 1) {
        strncpy(parent_path, "/", sizeof(parent_path));
    } else {
        memcpy(parent_path, path, slash - 1);
        parent_path[slash - 1] = '\0';
    }
    struct vfs_node *parent = NULL;
    int rc = vfs_lookup(proc_cwd_node(), parent_path, &parent);
    if (rc != 0) return rc;
    *out = vfs_create_file(parent, name);
    return *out == NULL ? -ZE_ROFS : 0;
}

static int node_write_permitted(const struct vfs_node *node)
{
    if (node == NULL) {
        return 0;
    }
    if (node->device != VFS_DEVICE_NONE) {
        return 1;
    }
    if (node->type != ZDT_FILE) {
        return 1;
    }
    int uid = proc_getuid();
    return uid == 0 || (unsigned int)uid == node->owner_uid;
}

static int node_write_permitted(const struct vfs_node *node);
static int node_owner_permitted(const struct vfs_node *node);

static void detach_vfs_node(struct vfs_node *node)
{
    struct vfs_node *parent = node->parent;
    struct vfs_node **link = &parent->children;
    while (*link != NULL && *link != node) {
        link = &(*link)->next;
    }
    if (*link != node) {
        return;
    }
    *link = node->next;
    node->next = NULL;
    node->parent = NULL;
    node->unlinked = 1;
    if (!proc_node_referenced(node)) {
        vfs_settle_unlinked_node(node);
    }
}

static int64_t sys_unlink_path(const char *path)
{
    struct vfs_node *node = NULL;
    int rc = vfs_lookup(proc_cwd_node(), path, &node);
    if (rc != 0) {
        return rc;
    }
    if (node == NULL) {
        return -ZE_NOENT;
    }
    if (node->type == ZDT_DIR) {
        return -ZE_ISDIR;
    }
    if (node->type != ZDT_FILE) {
        return -ZE_ISDIR;
    }
    if (node->device != VFS_DEVICE_NONE || !node->writable) {
        return -ZE_ROFS;
    }
    struct vfs_node *parent = node->parent;
    if (parent == NULL || parent->type != ZDT_DIR) {
        return -ZE_ROFS;
    }
    if (!node_owner_permitted(node)) {
        return -ZE_PERM;
    }
    if (node->mount != NULL) {
        if (node->mount->ops == NULL || node->mount->ops->unlink == NULL) {
            return -ZE_ROFS;
        }
        rc = node->mount->ops->unlink(node);
        if (rc != 0) {
            return rc;
        }
        detach_vfs_node(node);
        return 0;
    }
    if (parent->mount != NULL || !parent->writable) {
        return -ZE_ROFS;
    }
    detach_vfs_node(node);
    return 0;
}

/* Resolve a simple final component and its parent, rejecting traversal. */
static int rename_parent(const char *path, struct vfs_node **parent_out,
                         char name[ZEROS_NAME_MAX])
{
    size_t len = strlen(path);
    if (len == 0 || len >= ZEROS_PATH_MAX || path[len - 1] == '/') {
        return -ZE_INVAL;
    }
    size_t start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (path[i] == '/' || path[i] == '\0') {
            size_t part_len = i - start;
            if ((part_len == 1 && path[start] == '.') ||
                (part_len == 2 && path[start] == '.' && path[start + 1] == '.')) {
                return -ZE_INVAL;
            }
            start = i + 1;
        }
    }
    size_t slash = len;
    while (slash > 0 && path[slash - 1] != '/') slash--;
    size_t name_len = len - slash;
    if (name_len == 0) return -ZE_INVAL;
    if (name_len >= ZEROS_NAME_MAX) return -ZE_NAMETOOLONG;
    memcpy(name, path + slash, name_len);
    name[name_len] = '\0';
    char parent_path[ZEROS_PATH_MAX];
    if (slash == 0) {
        parent_path[0] = '.';
        parent_path[1] = '\0';
    } else if (slash == 1) {
        parent_path[0] = '/';
        parent_path[1] = '\0';
    } else {
        memcpy(parent_path, path, slash - 1);
        parent_path[slash - 1] = '\0';
    }
    int rc = vfs_lookup(proc_cwd_node(), parent_path, parent_out);
    if (rc != 0) return rc;
    if (*parent_out == NULL || (*parent_out)->type != ZDT_DIR) return -ZE_NOTDIR;
    return 0;
}

static int node_owner_permitted(const struct vfs_node *node)
{
    return proc_getuid() == 0 || (unsigned int)proc_getuid() == node->owner_uid;
}

static void detach_ramfs_file(struct vfs_node *node)
{
    struct vfs_node *parent = node->parent;
    struct vfs_node **link = &parent->children;
    while (*link != NULL && *link != node) link = &(*link)->next;
    if (*link != node) return;
    *link = node->next;
    node->next = NULL;
    node->parent = NULL;
    node->unlinked = 1;
    if (!proc_node_referenced(node)) vfs_settle_unlinked_node(node);
}

static int64_t sys_rename_paths(const char *oldpath, const char *newpath)
{
    struct vfs_node *old_parent = NULL, *new_parent = NULL;
    char old_name[ZEROS_NAME_MAX], new_name[ZEROS_NAME_MAX];
    int rc = rename_parent(oldpath, &old_parent, old_name);
    if (rc != 0) return rc;
    rc = rename_parent(newpath, &new_parent, new_name);
    if (rc != 0) return rc;
    struct vfs_node *source = NULL;
    rc = vfs_lookup(proc_cwd_node(), oldpath, &source);
    if (rc != 0) return rc;
    if (source == NULL) return -ZE_NOENT;
    if (source->type == ZDT_DIR) return -ZE_ISDIR;
    if (source->type != ZDT_FILE) return -ZE_INVAL;
    if (old_parent != new_parent) return -ZE_INVAL;
    if (source->device != VFS_DEVICE_NONE || !source->writable) return -ZE_ROFS;
    if (!node_owner_permitted(source)) return -ZE_PERM;
    struct vfs_node *target = NULL;
    rc = vfs_lookup(proc_cwd_node(), newpath, &target);
    if (rc != 0 && rc != -ZE_NOENT) return rc;
    if (target != NULL) {
        if (target->type == ZDT_DIR) return -ZE_ISDIR;
        if (target->type != ZDT_FILE) return -ZE_INVAL;
        if (target->device != VFS_DEVICE_NONE || !target->writable) return -ZE_ROFS;
        if (target->mount != source->mount) return -ZE_INVAL;
        if (!node_owner_permitted(target)) return -ZE_PERM;
        if (target == source) return 0;
    }
    if (source->mount != NULL) {
        if (source->mount->ops == NULL || source->mount->ops->rename == NULL) {
            return -ZE_ROFS;
        }
        rc = source->mount->ops->rename(source, target, new_name);
        if (rc != 0) return rc;
        if (target != NULL) detach_vfs_node(target);
        memcpy(source->name, new_name, strlen(new_name) + 1);
        return 0;
    }
    if (old_parent->mount != NULL || !old_parent->writable) return -ZE_ROFS;
    if (target != NULL) detach_ramfs_file(target);
    memcpy(source->name, new_name, strlen(new_name) + 1);
    return 0;
}

static int64_t sys_open(const char *path, int flags)
{
    int acc = flags & ZO_ACCMODE;
    if (acc != ZO_RDONLY && acc != ZO_WRONLY && acc != ZO_RDWR) {
        return -ZE_INVAL;
    }
    struct vfs_node *node = NULL;
    int created = 0;
    int rc = vfs_lookup(proc_cwd_node(), path, &node);
    if (rc != 0) {
        if (rc == -ZE_NOENT && (flags & ZO_CREAT)) {
            rc = create_path(path, &node);
            if (rc != 0) return rc;
            created = 1;
        } else {
            return rc;
        }
    }
    if (created) {
        node->owner_uid = (unsigned int)proc_getuid();
        node->owner_pid = (unsigned int)proc_getpid();
    }
    if (node->type == ZDT_DIR) {
        if (acc != ZO_RDONLY) {
            return -ZE_ISDIR;
        }
        if (flags & ZO_TRUNC) {
            return -ZE_ISDIR;
        }
    } else {
        int wants_write = (acc != ZO_RDONLY) || (flags & ZO_TRUNC);
        if (wants_write && !node_write_permitted(node)) {
            return -ZE_PERM;
        }
        if (acc != ZO_RDONLY && !node->writable) {
            return -ZE_ROFS;
        }
        if ((flags & ZO_TRUNC) && !node->writable) {
            return -ZE_ROFS;
        }
        if (flags & ZO_TRUNC) {
            rc = vfs_truncate_node(node);
            if (rc != 0) return rc;
        }
    }
    struct file *f = file_alloc_node(node, flags);
    if (f == NULL) {
        return -ZE_NOMEM;
    }
    if (flags & ZO_APPEND) f->offset = node->size;
    int fd = proc_fd_install(f);
    if (fd < 0) {
        file_put(f);
        return fd;
    }
    return fd;
}

static int64_t sys_pipe(uint64_t user_fds)
{
    struct file *read_file = NULL;
    struct file *write_file = NULL;
    int rc = pipe_create(&read_file, &write_file);
    if (rc != 0) {
        return rc;
    }
    int read_fd = proc_fd_install(read_file);
    if (read_fd < 0) {
        file_put(read_file);
        file_put(write_file);
        return read_fd;
    }
    int write_fd = proc_fd_install(write_file);
    if (write_fd < 0) {
        proc_fd_close(read_fd);
        file_put(write_file);
        return write_fd;
    }
    int pair[2] = { read_fd, write_fd };
    if (copy_to_user(user_fds, pair, sizeof(pair)) != 0) {
        proc_fd_close(read_fd);
        proc_fd_close(write_fd);
        return -ZE_FAULT;
    }
    return 0;
}

static int64_t sys_lseek(int fd, int64_t off, int whence)
{
    struct file *f = proc_fd_get(fd);
    if (f == NULL) {
        return -ZE_BADF;
    }
    if (f->type != FILE_TYPE_NODE) {
        return -ZE_SPIPE;
    }
    if (f->node->type == ZDT_DIR) {
        return -ZE_ISDIR;
    }
    uint64_t base = 0;
    switch (whence) {
    case ZSEEK_SET:
        base = 0;
        break;
    case ZSEEK_CUR:
        base = f->offset;
        break;
    case ZSEEK_END:
        base = f->node->size;
        break;
    default:
        return -ZE_INVAL;
    }
    uint64_t result;
    if (off < 0) {
        uint64_t mag = (uint64_t)(-(off + 1)) + 1ULL;
        if (mag > base) {
            return -ZE_INVAL;
        }
        result = base - mag;
    } else {
        uint64_t add = (uint64_t)off;
        if (add > 0x7FFFFFFFFFFFFFFFULL - base) {
            return -ZE_INVAL;
        }
        result = base + add;
    }
    f->offset = result;
    return (int64_t)result;
}

static int64_t sys_stat_path(const char *path, uint64_t ubuf)
{
    struct vfs_node *node = NULL;
    int rc = vfs_lookup(proc_cwd_node(), path, &node);
    if (rc != 0) {
        return rc;
    }
    struct zeros_stat st;
    st.type = node->type;
    st.reserved = 0;
    st.size = node->size;
    st.owner_uid = node->owner_uid;
    st.owner_pid = node->owner_pid;
    if (copy_to_user(ubuf, &st, sizeof(st)) != 0) {
        return -ZE_FAULT;
    }
    return 0;
}

static int64_t sys_getdents(int fd, uint64_t ubuf, size_t len)
{
    struct file *f = proc_fd_get(fd);
    if (f == NULL || !file_readable(f)) {
        return -ZE_BADF;
    }
    if (f->type != FILE_TYPE_NODE || f->node->type != ZDT_DIR) {
        return -ZE_NOTDIR;
    }
    if (len == 0) {
        return 0;
    }
    size_t entry_size = sizeof(struct zeros_dirent);
    size_t max_entries = len / entry_size;
    if (max_entries == 0) {
        return -ZE_INVAL;
    }
    uint64_t idx = f->offset;
    size_t written = 0;
    struct zeros_dirent ent;
    while (written / entry_size < max_entries) {
        struct vfs_node *child = f->node->children;
        for (uint64_t i = 0; child != NULL && i < idx; i++) {
            child = child->next;
        }
        if (child == NULL) {
            break;
        }
        memset(&ent, 0, sizeof(ent));
        ent.type = child->type;
        strncpy(ent.name, child->name, ZEROS_NAME_MAX - 1);
        if (copy_to_user(ubuf + written, &ent, entry_size) != 0) {
            return -ZE_FAULT;
        }
        written += entry_size;
        idx++;
    }
    f->offset = idx;
    return (int64_t)written;
}

static int64_t sys_chdir_path(const char *path)
{
    struct vfs_node *node = NULL;
    int rc = vfs_lookup(proc_cwd_node(), path, &node);
    if (rc != 0) {
        return rc;
    }
    if (node->type != ZDT_DIR) {
        return -ZE_NOTDIR;
    }
    return proc_chdir_node(node);
}

static int64_t sys_getcwd(uint64_t ubuf, size_t len)
{
    char path[ZEROS_PATH_MAX];
    long n = vfs_build_path(proc_cwd_node(), path, sizeof(path));
    if (n < 0) {
        return n;
    }
    if (len < (size_t)n) {
        return -ZE_RANGE;
    }
    if (copy_to_user(ubuf, path, (size_t)n) != 0) {
        return -ZE_FAULT;
    }
    return (int64_t)n;
}

#define EXEC_ARG_MAX ZEROS_ARG_MAX
#define EXEC_ARG_LEN ZEROS_ARG_LEN

static int copy_exec_argv(uint64_t uargv, const char *path,
                          char (*storage)[EXEC_ARG_LEN],
                          const char **ptrs, int *argc_out)
{
    int argc = 0;
    if (uargv != 0) {
        for (;;) {
            uint64_t up = 0;
            if (copy_from_user(&up, uargv + (uint64_t)argc * sizeof(uint64_t),
                               sizeof(up)) != 0) {
                return -ZE_FAULT;
            }
            if (up == 0) {
                break;
            }
            if (argc >= EXEC_ARG_MAX) {
                return -ZE_2BIG;
            }
            if (copy_user_string(storage[argc], up, EXEC_ARG_LEN) != 0) {
                return -ZE_FAULT;
            }
            ptrs[argc] = storage[argc];
            argc++;
        }
    }
    if (argc == 0) {
        size_t len = strlen(path) + 1;
        if (len > EXEC_ARG_LEN) {
            return -ZE_NAMETOOLONG;
        }
        memcpy(storage[0], path, len);
        ptrs[0] = storage[0];
        argc = 1;
    }
    *argc_out = argc;
    return 0;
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
    int restored_context = 0;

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
        char path[ZEROS_PATH_MAX];
        if (copy_user_string(path, a1, sizeof(path)) != 0) {
            ret = -ZE_FAULT;
            break;
        }
        char arg_store[EXEC_ARG_MAX][EXEC_ARG_LEN];
        const char *arg_ptrs[EXEC_ARG_MAX];
        int argc = 0;
        int arc = copy_exec_argv(a2, path, arg_store, arg_ptrs, &argc);
        if (arc != 0) {
            ret = arc;
            break;
        }
        ret = proc_exec(r, path, arg_ptrs, argc);
        break;
    }
    case SYS_WAITPID: {
        int status = 0;
        int rc = proc_waitpid((int)a1, &status, (int)a3);
        if (rc > 0 && a2 != 0) {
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
    case SYS_OPEN: {
        char path[ZEROS_PATH_MAX];
        if (copy_user_string(path, a1, sizeof(path)) != 0) {
            ret = -ZE_FAULT;
        } else {
            ret = sys_open(path, (int)a2);
        }
        break;
    }
    case SYS_CLOSE:
        ret = proc_fd_close((int)a1);
        break;
    case SYS_LSEEK:
        ret = sys_lseek((int)a1, (int64_t)a2, (int)a3);
        break;
    case SYS_STAT: {
        char path[ZEROS_PATH_MAX];
        if (copy_user_string(path, a1, sizeof(path)) != 0) {
            ret = -ZE_FAULT;
        } else {
            ret = sys_stat_path(path, a2);
        }
        break;
    }
    case SYS_GETDENTS:
        ret = sys_getdents((int)a1, a2, (size_t)a3);
        break;
    case SYS_CHDIR: {
        char path[ZEROS_PATH_MAX];
        if (copy_user_string(path, a1, sizeof(path)) != 0) {
            ret = -ZE_FAULT;
        } else {
            ret = sys_chdir_path(path);
        }
        break;
    }
    case SYS_GETCWD:
        ret = sys_getcwd(a1, (size_t)a2);
        break;
    case SYS_DUP:
        ret = a1 >= ZEROS_MAX_FDS ? -ZE_BADF : proc_fd_dup((int)a1, 0);
        break;
    case SYS_DUP2:
        ret = (a1 >= ZEROS_MAX_FDS || a2 >= ZEROS_MAX_FDS)
            ? -ZE_BADF : proc_fd_dup2((int)a1, (int)a2);
        break;
    case SYS_FCNTL:
        if (a1 >= ZEROS_MAX_FDS) {
            ret = -ZE_BADF;
        } else if (a2 > 0x7FFFFFFFULL) {
            ret = -ZE_INVAL;
        } else {
            ret = proc_fd_fcntl((int)a1, (int)a2, (long)a3);
        }
        break;
    case SYS_PIPE:
        ret = sys_pipe(a1);
        break;
    case SYS_KILL:
        ret = ((int64_t)(int32_t)a1 != (int64_t)a1 ||
               a2 > 0x7FFFFFFFULL)
            ? -ZE_INVAL : proc_kill((int)(int32_t)a1, (int)a2);
        break;
    case SYS_SIGACTION: {
        struct zeros_sigaction action;
        struct zeros_sigaction old_action;
        const struct zeros_sigaction *action_ptr = NULL;
        if (a2 != 0) {
            if (copy_from_user(&action, a2, sizeof(action)) != 0) {
                ret = -ZE_FAULT;
                break;
            }
            action_ptr = &action;
        }
        ret = (a1 > 0x7FFFFFFFULL)
            ? -ZE_INVAL
            : proc_sigaction((int)a1, NULL, a3 ? &old_action : NULL);
        if (ret == 0 && a3 != 0 &&
            copy_to_user(a3, &old_action, sizeof(old_action)) != 0) {
            ret = -ZE_FAULT;
        }
        if (ret == 0 && action_ptr != NULL) {
            ret = proc_sigaction((int)a1, action_ptr, NULL);
        }
        break;
    }
    case SYS_GETPGID:
        ret = a1 > 0x7FFFFFFFULL ? -ZE_INVAL : proc_getpgid((int)a1);
        break;
    case SYS_SETPGID:
        ret = (a1 > 0x7FFFFFFFULL || a2 > 0x7FFFFFFFULL)
            ? -ZE_INVAL : proc_setpgid((int)a1, (int)a2);
        break;
    case SYS_SETSID:
        ret = proc_setsid();
        break;
    case SYS_SIGRETURN:
        ret = proc_sigreturn(r);
        restored_context = (ret == 0);
        break;
    case SYS_TCGETPGRP:
        ret = (a1 > 0x7FFFFFFFULL) ? -ZE_INVAL : proc_tcgetpgrp((int)a1);
        break;
    case SYS_TCSETPGRP:
        ret = (a1 > 0x7FFFFFFFULL || a2 > 0x7FFFFFFFULL)
            ? -ZE_INVAL : proc_tcsetpgrp((int)a1, (int)a2);
        break;
    case SYS_MOUNT: {
        char mountpoint[ZEROS_PATH_MAX];
        if (a1 > 0x7FFFFFFFULL || a2 > 0x7FFFFFFFULL) {
            ret = -ZE_INVAL;
        } else if (copy_user_string(mountpoint, a3, sizeof(mountpoint)) != 0) {
            ret = -ZE_FAULT;
        } else {
            ret = vfs_mount_partition((int)a1, (int)a2, mountpoint);
        }
        break;
    }
    case SYS_REBOOT:
        if (proc_getpid() != 1) {
            ret = -ZE_PERM;
        } else {
            console_puts("\n[systemz] rebooting...\n");
            outb(0x64, 0xFE);
            for (;;) {
                __asm__ volatile("cli; hlt");
            }
        }
        break;
    case SYS_POWEROFF:
        if (proc_getpid() != 1) {
            ret = -ZE_PERM;
        } else {
            console_puts("\n[systemz] poweroff\n");
            /* QEMU/Bochs ACPI and legacy shutdown ports. */
            outw(0x604, 0x2000);
            outw(0xB004, 0x2000);
            outw(0x4004, 0x3400);
            for (;;) {
                __asm__ volatile("cli; hlt");
            }
        }
        break;
    case SYS_UNLINK: {
        char path[ZEROS_PATH_MAX];
        if (copy_user_string(path, a1, sizeof(path)) != 0) {
            ret = -ZE_FAULT;
        } else {
            ret = sys_unlink_path(path);
        }
        break;
    }
    case SYS_RENAME: {
        char oldpath[ZEROS_PATH_MAX];
        char newpath[ZEROS_PATH_MAX];
        if (copy_user_string(oldpath, a1, sizeof(oldpath)) != 0 ||
            copy_user_string(newpath, a2, sizeof(newpath)) != 0) {
            ret = -ZE_FAULT;
        } else {
            ret = sys_rename_paths(oldpath, newpath);
        }
        break;
    }
    case SYS_GETUID:
        ret = proc_getuid();
        break;
    case SYS_SETUID:
        if (a1 > 0xFFFFFFFFULL) {
            ret = proc_getuid() == 0 ? -ZE_INVAL : -ZE_PERM;
        } else {
            ret = proc_setuid((unsigned int)a1);
        }
        break;
    default:
        (void)a5;
        (void)a6;
        ret = -ZE_NOSYS;
        break;
    }
    if (!restored_context) {
        r->rax = (uint64_t)ret;
    }
    proc_deliver_signal(r);
}
