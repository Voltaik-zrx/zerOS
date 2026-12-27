#ifndef ZEROX_FILE_H
#define ZEROX_FILE_H

#include <zerox/types.h>
#include <zeros/syscall.h>

struct vfs_node;

enum file_type {
    FILE_TYPE_NODE = 1,
    FILE_TYPE_CONSOLE = 2,
    FILE_TYPE_PIPE_READ = 3,
    FILE_TYPE_PIPE_WRITE = 4
};

struct pipe_state;

struct file {
    uint32_t refs;
    uint32_t type;
    int flags;
    uint64_t offset;
    struct vfs_node *node;
    int console_id;             /* 0 = stdin, 1 = stdout/stderr */
    struct pipe_state *pipe;
};

struct file *file_alloc_node(struct vfs_node *node, int flags);
struct file *file_alloc_console(int console_id, int flags);
void file_get(struct file *f);
void file_put(struct file *f);

static inline int file_readable(const struct file *f)
{
    return (f->flags & ZO_ACCMODE) != ZO_WRONLY;
}

static inline int file_writable(const struct file *f)
{
    return (f->flags & ZO_ACCMODE) != ZO_RDONLY;
}

#endif
