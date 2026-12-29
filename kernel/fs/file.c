#include <zerox/file.h>
#include <zerox/vfs.h>
#include <zerox/kheap.h>
#include <zerox/pipe.h>

struct file *file_alloc_node(struct vfs_node *node, int flags)
{
    if (node == NULL) {
        return NULL;
    }
    struct file *f = kzalloc(sizeof(*f));
    if (f == NULL) {
        return NULL;
    }
    f->refs = 1;
    f->type = FILE_TYPE_NODE;
    f->flags = flags;
    f->offset = 0;
    f->node = node;
    node->open_refs++;
    f->console_id = 0;
    return f;
}

struct file *file_alloc_console(int console_id, int flags)
{
    struct file *f = kzalloc(sizeof(*f));
    if (f == NULL) {
        return NULL;
    }
    f->refs = 1;
    f->type = FILE_TYPE_CONSOLE;
    f->flags = flags;
    f->offset = 0;
    f->node = NULL;
    f->console_id = console_id;
    return f;
}

void file_get(struct file *f)
{
    if (f != NULL) {
        f->refs++;
    }
}

void file_put(struct file *f)
{
    if (f == NULL) {
        return;
    }
    if (f->refs > 0) {
        f->refs--;
    }
    if (f->refs == 0) {
        struct vfs_node *node = (f->type == FILE_TYPE_NODE) ? f->node : NULL;
        if (f->type == FILE_TYPE_PIPE_READ || f->type == FILE_TYPE_PIPE_WRITE) {
            pipe_file_release(f);
        }
        kfree(f);
        if (node != NULL) {
            if (node->open_refs > 0) {
                node->open_refs--;
            }
            vfs_settle_unlinked_node(node);
        }
    }
}
