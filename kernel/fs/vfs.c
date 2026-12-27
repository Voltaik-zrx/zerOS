/*
 * Zerox virtual filesystem core.
 *
 * Nodes form a tree rooted at "/". Path resolution understands absolute and
 * relative paths plus "." and "..". The initial filesystem is the read-only
 * Zerofs initramfs image loaded by zerofs_init(); file contents point
 * directly into that image, so mounting it does not copy file bytes.
 */

#include <zerox/vfs.h>
#include <zerox/kheap.h>
#include <zerox/string.h>
#include <zerox/kprintf.h>
#include <zeros/syscall.h>

static struct vfs_node *root_node;

void vfs_init(void)
{
    root_node = kzalloc(sizeof(*root_node));
    if (root_node == NULL) {
        kpanic("vfs: cannot allocate root node");
    }
    root_node->type = ZDT_DIR;
    root_node->name[0] = '\0';
    root_node->parent = NULL;
    root_node->children = NULL;
    root_node->next = NULL;
    root_node->data = NULL;
    root_node->size = 0;
    root_node->writable = 0;
}

struct vfs_node *vfs_root(void)
{
    return root_node;
}

/* Minimal device directory. /dev/null is empty and /dev/zero supplies
 * zero-filled bytes to readers. The zbash layer discards /dev/null writes. */
void devfs_init(void)
{
    struct vfs_node *dev = vfs_add_node(root_node, "dev", ZDT_DIR, NULL, 0, 0);
    if (dev == NULL) {
        kprintf("[vfs] warning: cannot create /dev\n");
        return;
    }
    static const uint8_t empty[1] = { 0 };
    struct vfs_node *null_node =
        vfs_add_node(dev, "null", ZDT_FILE, empty, 0, 0);
    if (null_node == NULL) {
        kprintf("[vfs] warning: cannot create /dev/null\n");
    } else {
        null_node->device = VFS_DEVICE_NULL;
    }
    struct vfs_node *zero_node =
        vfs_add_node(dev, "zero", ZDT_FILE, empty, 0, 0);
    if (zero_node == NULL) {
        kprintf("[vfs] warning: cannot create /dev/zero\n");
    } else {
        zero_node->device = VFS_DEVICE_ZERO;
    }
}

static struct vfs_node *find_child(struct vfs_node *dir, const char *name)
{
    for (struct vfs_node *c = dir->children; c != NULL; c = c->next) {
        if (strcmp(c->name, name) == 0) {
            return c;
        }
    }
    return NULL;
}

static int valid_name(const char *name)
{
    if (name == NULL || name[0] == '\0') {
        return 0;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return 0;
    }
    size_t len = strlen(name);
    if (len >= ZEROS_NAME_MAX) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        if (name[i] == '/') {
            return 0;
        }
    }
    return 1;
}

static struct vfs_node *vfs_add_node_impl(struct vfs_node *dir,
                                           const char *name, uint32_t type,
                                           const uint8_t *data, uint64_t size,
                                           uint32_t writable,
                                           struct vfs_node **created)
{
    if (dir == NULL || dir->type != ZDT_DIR || !valid_name(name) ||
        (type != ZDT_DIR && type != ZDT_FILE) ||
        (type == ZDT_FILE && size != 0 && data == NULL)) {
        return NULL;
    }
    if (find_child(dir, name) != NULL) {
        return NULL;
    }
    struct vfs_node *node = kzalloc(sizeof(*node));
    if (node == NULL) {
        return NULL;
    }
    strncpy(node->name, name, ZEROS_NAME_MAX - 1);
    node->name[ZEROS_NAME_MAX - 1] = '\0';
    node->type = type;
    node->writable = writable;
    node->device = VFS_DEVICE_NONE;
    node->data = (type == ZDT_FILE) ? data : NULL;
    node->size = (type == ZDT_FILE) ? size : 0;
    node->parent = dir;
    node->children = NULL;
    node->next = NULL;
    node->txn_next = NULL;

    if (dir->children == NULL) {
        dir->children = node;
    } else {
        struct vfs_node *tail = dir->children;
        while (tail->next != NULL) {
            tail = tail->next;
        }
        tail->next = node;
    }
    if (created != NULL) {
        node->txn_next = *created;
        *created = node;
    }
    return node;
}

struct vfs_node *vfs_add_node(struct vfs_node *dir, const char *name,
                              uint32_t type, const uint8_t *data,
                              uint64_t size, uint32_t writable)
{
    return vfs_add_node_impl(dir, name, type, data, size, writable, NULL);
}

struct vfs_node *vfs_add_node_tracked(struct vfs_node *dir, const char *name,
                                      uint32_t type, const uint8_t *data,
                                      uint64_t size, uint32_t writable,
                                      struct vfs_node **created)
{
    if (created == NULL) {
        return NULL;
    }
    return vfs_add_node_impl(dir, name, type, data, size, writable, created);
}

void vfs_commit_nodes(struct vfs_node *created)
{
    while (created != NULL) {
        struct vfs_node *next = created->txn_next;
        created->txn_next = NULL;
        created = next;
    }
}

void vfs_rollback_nodes(struct vfs_node *created)
{
    while (created != NULL) {
        struct vfs_node *node = created;
        created = node->txn_next;
        struct vfs_node *parent = node->parent;
        if (parent != NULL) {
            struct vfs_node **link = &parent->children;
            while (*link != NULL && *link != node) {
                link = &(*link)->next;
            }
            if (*link == node) {
                *link = node->next;
            }
        }
        kfree(node);
    }
}

int vfs_lookup(struct vfs_node *base, const char *path,
               struct vfs_node **out)
{
    if (out == NULL) {
        return -ZE_INVAL;
    }
    if (path == NULL || path[0] == '\0') {
        return -ZE_NOENT;
    }
    struct vfs_node *cur = (path[0] == '/') ? root_node
                                            : (base != NULL ? base : root_node);
    if (cur == NULL) {
        return -ZE_NOENT;
    }

    const char *p = path;
    while (*p != '\0') {
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        char comp[ZEROS_NAME_MAX];
        size_t len = 0;
        while (*p != '\0' && *p != '/') {
            if (len + 1 >= sizeof(comp)) {
                return -ZE_NAMETOOLONG;
            }
            comp[len++] = *p++;
        }
        comp[len] = '\0';

        if (strcmp(comp, ".") == 0) {
            continue;
        }
        if (strcmp(comp, "..") == 0) {
            if (cur->parent != NULL) {
                cur = cur->parent;
            }
            continue;
        }
        if (cur->type != ZDT_DIR) {
            return -ZE_NOTDIR;
        }
        struct vfs_node *next = find_child(cur, comp);
        if (next == NULL) {
            return -ZE_NOENT;
        }
        cur = next;
    }

    size_t plen = strlen(path);
    if (plen > 0 && path[plen - 1] == '/' && cur->type != ZDT_DIR) {
        return -ZE_NOTDIR;
    }
    *out = cur;
    return 0;
}

int64_t vfs_read_node(struct vfs_node *node, uint64_t off, void *buf,
                      size_t len)
{
    if (node == NULL || buf == NULL) {
        return -ZE_INVAL;
    }
    if (node->type != ZDT_FILE) {
        return -ZE_ISDIR;
    }
    if (node->device == VFS_DEVICE_NULL) {
        return 0;
    }
    if (node->device == VFS_DEVICE_ZERO) {
        memset(buf, 0, len);
        return (int64_t)len;
    }
    if (off >= node->size) {
        return 0;
    }
    uint64_t avail = node->size - off;
    if ((uint64_t)len > avail) {
        len = (size_t)avail;
    }
    memcpy(buf, node->data + off, len);
    return (int64_t)len;
}

long vfs_build_path(struct vfs_node *node, char *buf, size_t cap)
{
    if (node == NULL || buf == NULL || cap < 2) {
        return -ZE_RANGE;
    }
    struct vfs_node *stack[32];
    int depth = 0;
    struct vfs_node *cur = node;
    while (cur != NULL && cur->parent != NULL) {
        if (depth >= (int)ARRAY_SIZE(stack)) {
            return -ZE_NAMETOOLONG;
        }
        stack[depth++] = cur;
        cur = cur->parent;
    }

    size_t pos = 0;
    buf[pos++] = '/';
    for (int i = depth - 1; i >= 0; i--) {
        if (i != depth - 1) {
            if (pos + 1 >= cap) {
                return -ZE_RANGE;
            }
            buf[pos++] = '/';
        }
        size_t len = strlen(stack[i]->name);
        if (pos + len + 1 > cap) {
            return -ZE_RANGE;
        }
        memcpy(buf + pos, stack[i]->name, len);
        pos += len;
    }
    buf[pos] = '\0';
    return (long)(pos + 1);
}

static unsigned int count_nodes(struct vfs_node *node, uint32_t *dirs,
                                uint32_t *files)
{
    unsigned int nodes = 0;
    if (node->type == ZDT_DIR) {
        (*dirs)++;
    } else {
        (*files)++;
    }
    nodes++;
    for (struct vfs_node *c = node->children; c != NULL; c = c->next) {
        nodes += count_nodes(c, dirs, files);
    }
    return nodes;
}

void vfs_stats(uint32_t *nodes, uint32_t *dirs, uint32_t *files)
{
    uint32_t n = 0, d = 0, f = 0;
    if (root_node != NULL) {
        for (struct vfs_node *c = root_node->children; c != NULL; c = c->next) {
            n += count_nodes(c, &d, &f);
        }
    }
    if (nodes != NULL) *nodes = n;
    if (dirs != NULL) *dirs = d;
    if (files != NULL) *files = f;
}
