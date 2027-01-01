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
#include <zerox/pmm.h>
#include <zerox/timer.h>
#include <zerox/ata.h>
#include <zerox/ramdisk.h>
#include <zeros/syscall.h>

static struct vfs_node *root_node;

#define CMDLINE_MAX 256
static char boot_cmdline[CMDLINE_MAX + 1];

#define MOUNT_MAX 16
static char mounted_paths[MOUNT_MAX][ZEROS_PATH_MAX];
static uint32_t mounted_path_count;

static size_t append_text(char *dst, size_t cap, size_t pos, const char *src)
{
    while (*src != '\0' && pos + 1 < cap) dst[pos++] = *src++;
    dst[pos] = '\0';
    return pos;
}

static size_t append_u64(char *dst, size_t cap, size_t pos, uint64_t value)
{
    char digits[24];
    size_t n = 0;
    do { digits[n++] = (char)('0' + value % 10); value /= 10; } while (value && n < sizeof(digits));
    while (n && pos + 1 < cap) dst[pos++] = digits[--n];
    dst[pos] = '\0';
    return pos;
}

static size_t proc_contents(uint32_t device, char *dst, size_t cap)
{
    size_t pos = 0;
    dst[0] = '\0';
    if (device == VFS_DEVICE_PROC_UPTIME) {
        pos = append_u64(dst, cap, pos, timer_uptime_ms() / 1000);
        pos = append_text(dst, cap, pos, ".");
        pos = append_u64(dst, cap, pos, (timer_uptime_ms() % 1000) / 10);
        return append_text(dst, cap, pos, " 0.00\n");
    }
    if (device == VFS_DEVICE_PROC_MEMINFO) {
        struct pmm_stats stats = pmm_get_stats();
        pos = append_text(dst, cap, pos, "MemTotal: ");
        pos = append_u64(dst, cap, pos, stats.usable_bytes / 1024);
        pos = append_text(dst, cap, pos, " kB\nMemFree: ");
        pos = append_u64(dst, cap, pos, ((uint64_t)stats.free_pages * PMM_PAGE_SIZE) / 1024);
        return append_text(dst, cap, pos, " kB\n");
    }
    if (device == VFS_DEVICE_PROC_PARTITIONS) {
        pos = append_text(dst, cap, pos, "major minor  #blocks  name\n");
        for (int d = 0; d < ATA_MAX_DRIVES; d++) {
            struct ata_dev *drive = ata_drive(d);
            if (drive == NULL || !drive->present) continue;
            for (int p = 0; p < ata_partition_count(d); p++) {
                uint32_t lba = 0, sectors = 0;
                uint8_t type = 0;
                if (ata_get_partition(d, p, &lba, &sectors, &type) != 0) continue;
                UNUSED(lba); UNUSED(type);
                pos = append_text(dst, cap, pos, "  3 ");
                pos = append_u64(dst, cap, pos, (uint64_t)d * ATA_MAX_PARTITIONS + p + 1);
                pos = append_text(dst, cap, pos, " ");
                pos = append_u64(dst, cap, pos, ((uint64_t)sectors * 512) / 1024);
                pos = append_text(dst, cap, pos, " hd");
                pos = append_text(dst, cap, pos, d == 0 ? "a" : "b");
                pos = append_text(dst, cap, pos, "p");
                pos = append_u64(dst, cap, pos, (uint64_t)p + 1);
                pos = append_text(dst, cap, pos, "\n");
            }
        }
        return pos;
    }
    if (device == VFS_DEVICE_PROC_CMDLINE) {
        pos = append_text(dst, cap, pos, boot_cmdline);
        return append_text(dst, cap, pos, "\n");
    }
    return 0;
}

/* Copy the Multiboot kernel command line into kernel-owned storage,
 * sanitising control bytes so procfs can serve it safely after boot. */
void vfs_set_cmdline(const char *cmdline)
{
    size_t n = 0;
    if (cmdline != NULL) {
        while (n < CMDLINE_MAX && cmdline[n] != '\0') {
            char c = cmdline[n];
            if (c < 0x20 || c >= 0x7f) c = ' ';
            boot_cmdline[n++] = c;
        }
    }
    boot_cmdline[n] = '\0';
}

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
    root_node->capacity = 0;
    root_node->data_owned = 0;
    root_node->writable = 0;
    root_node->device = VFS_DEVICE_NONE;
    root_node->owner_uid = 0;
    root_node->owner_pid = 0;
    root_node->mount = NULL;
    root_node->fs_index = 0;
    root_node->open_refs = 0;
    root_node->unlinked = 0;
}

struct vfs_node *vfs_root(void)
{
    return root_node;
}

/* Minimal device directory. /dev/null is empty, /dev/zero supplies
 * zero-filled bytes to readers and /dev/ram0 is a writable 64 KiB RAM disk.
 * The zbash layer discards /dev/null writes. */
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
    struct vfs_node *ram0 = vfs_add_node(dev, "ram0", ZDT_FILE, NULL, 0, 1);
    if (ram0 == NULL) {
        kprintf("[vfs] warning: cannot create /dev/ram0\n");
    } else {
        ram0->device = VFS_DEVICE_RAMDISK;
        ram0->size = RAMDISK_SIZE;
    }
}

void procfs_init(void)
{
    struct vfs_node *proc = vfs_add_node(root_node, "proc", ZDT_DIR, NULL, 0, 0);
    if (proc == NULL) { kprintf("[vfs] warning: cannot create /proc\n"); return; }
    const char *names[] = { "uptime", "meminfo", "partitions", "cmdline" };
    const uint32_t devices[] = { VFS_DEVICE_PROC_UPTIME, VFS_DEVICE_PROC_MEMINFO,
                                 VFS_DEVICE_PROC_PARTITIONS, VFS_DEVICE_PROC_CMDLINE };
    for (size_t i = 0; i < ARRAY_SIZE(names); i++) {
        struct vfs_node *node = vfs_add_node(proc, names[i], ZDT_FILE, NULL, 0, 0);
        if (node == NULL) { kprintf("[vfs] warning: cannot create /proc/%s\n", names[i]); continue; }
        node->device = devices[i];
    }
}

void ramfs_init(void)
{
    struct vfs_node *tmp = vfs_add_node(root_node, "tmp", ZDT_DIR, NULL, 0, 1);
    if (tmp == NULL) kprintf("[vfs] warning: cannot create writable /tmp ramfs\n");
    else kprintf("[vfs] writable ramfs ready at /tmp\n");
    struct vfs_node *run = vfs_add_node(root_node, "run", ZDT_DIR, NULL, 0, 1);
    struct vfs_node *run_sz = NULL;
    if (run == NULL) {
        kprintf("[vfs] warning: cannot create writable /run ramfs\n");
    } else {
        run_sz = vfs_add_node(run, "systemz", ZDT_DIR, NULL, 0, 1);
        if (run_sz == NULL ||
            vfs_add_node(run_sz, "ipc", ZDT_DIR, NULL, 0, 1) == NULL) {
            kprintf("[vfs] warning: cannot create /run/systemz/ipc\n");
        } else {
            kprintf("[vfs] writable ramfs ready at /run/systemz/ipc\n");
        }
        if (run_sz == NULL ||
            vfs_add_node(run_sz, "notify", ZDT_DIR, NULL, 0, 1) == NULL) {
            kprintf("[vfs] warning: cannot create /run/systemz/notify\n");
        } else {
            kprintf("[vfs] writable ramfs ready at /run/systemz/notify\n");
        }
    }
    struct vfs_node *var = vfs_add_node(root_node, "var", ZDT_DIR, NULL, 0, 1);
    struct vfs_node *var_log = NULL;
    if (var == NULL) {
        kprintf("[vfs] warning: cannot create writable /var ramfs\n");
    } else {
        var_log = vfs_add_node(var, "log", ZDT_DIR, NULL, 0, 1);
        if (var_log == NULL ||
            vfs_add_node(var_log, "systemz", ZDT_DIR, NULL, 0, 1) == NULL) {
            kprintf("[vfs] warning: cannot create /var/log/systemz\n");
        } else {
            kprintf("[vfs] writable ramfs ready at /var/log/systemz\n");
        }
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
    node->owner_uid = 0;
    node->owner_pid = 0;
    node->data = (type == ZDT_FILE) ? data : NULL;
    node->size = (type == ZDT_FILE) ? size : 0;
    node->capacity = (type == ZDT_FILE) ? size : 0;
    node->data_owned = 0;
    node->mount = NULL;
    node->fs_index = 0;
    node->parent = dir;
    node->children = NULL;
    node->next = NULL;
    node->txn_next = NULL;
    node->open_refs = 0;
    node->unlinked = 0;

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

struct vfs_node *vfs_create_file(struct vfs_node *parent, const char *name)
{
    if (parent == NULL || parent->type != ZDT_DIR) return NULL;
    if (parent->mount != NULL && parent->mount->ops != NULL &&
        parent->mount->ops->create != NULL) {
        return parent->mount->ops->create(parent, name);
    }
    if (!parent->writable) return NULL;
    return vfs_add_node(parent, name, ZDT_FILE, NULL, 0, 1);
}

void vfs_settle_unlinked_node(struct vfs_node *node)
{
    if (node == NULL || !node->unlinked || node->parent != NULL ||
        node->open_refs != 0) {
        return;
    }
    if (node->mount != NULL && node->mount->ops != NULL &&
        node->mount->ops->release != NULL) {
        node->mount->ops->release(node);
    }
    if (node->data_owned && node->data != NULL) {
        kfree((void *)node->data);
    }
    node->data = NULL;
    kfree(node);
}

int vfs_truncate_node(struct vfs_node *node)
{
    if (node == NULL || node->type != ZDT_FILE) return -ZE_INVAL;
    if (!node->writable) return -ZE_ROFS;
    if (node->mount != NULL && node->mount->ops != NULL &&
        node->mount->ops->truncate != NULL) {
        return node->mount->ops->truncate(node);
    }
    if (node->device == VFS_DEVICE_RAMDISK) {
        ramdisk_clear();
        return 0;
    }
    if (node->data_owned && node->data != NULL) kfree((void *)node->data);
    node->data = NULL;
    node->size = 0;
    node->capacity = 0;
    node->data_owned = 0;
    return 0;
}

int vfs_mount_check(const char *mountpoint)
{
    if (mountpoint == NULL || mountpoint[0] != '/') {
        return -ZE_INVAL;
    }
    if (strlen(mountpoint) >= ZEROS_PATH_MAX) {
        return -ZE_NAMETOOLONG;
    }
    if (mounted_path_count >= MOUNT_MAX) {
        return -ZE_NOSPC;
    }
    for (uint32_t i = 0; i < mounted_path_count; i++) {
        if (strcmp(mounted_paths[i], mountpoint) == 0) {
            return -ZE_EXIST;
        }
    }
    struct vfs_node *existing = NULL;
    if (vfs_lookup(vfs_root(), mountpoint, &existing) == 0) {
        return -ZE_EXIST;
    }
    return 0;
}

int vfs_mount_register(const char *mountpoint)
{
    if (mountpoint == NULL || mountpoint[0] != '/') {
        return -ZE_INVAL;
    }
    if (strlen(mountpoint) >= ZEROS_PATH_MAX) {
        return -ZE_NAMETOOLONG;
    }
    if (mounted_path_count >= MOUNT_MAX) {
        return -ZE_NOSPC;
    }
    for (uint32_t i = 0; i < mounted_path_count; i++) {
        if (strcmp(mounted_paths[i], mountpoint) == 0) {
            return -ZE_EXIST;
        }
    }
    strcpy(mounted_paths[mounted_path_count++], mountpoint);
    return 0;
}

static struct vfs_node *mount_find_child(struct vfs_node *dir,
                                         const char *name)
{
    for (struct vfs_node *c = dir->children; c != NULL; c = c->next) {
        if (strcmp(c->name, name) == 0) {
            return c;
        }
    }
    return NULL;
}

struct vfs_node *vfs_ensure_mount_dir(const char *mountpoint,
                                      struct vfs_node **created)
{
    if (mountpoint == NULL || mountpoint[0] != '/' || created == NULL) {
        return NULL;
    }
    struct vfs_node *dir = vfs_root();
    const char *p = mountpoint;
    while (*p != '\0') {
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        const char *start = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        size_t len = (size_t)(p - start);
        if (len == 0 || len >= ZEROS_NAME_MAX) {
            return NULL;
        }
        char comp[ZEROS_NAME_MAX];
        memcpy(comp, start, len);
        comp[len] = '\0';
        struct vfs_node *child = mount_find_child(dir, comp);
        if (child == NULL) {
            child = vfs_add_node_tracked(dir, comp, ZDT_DIR, NULL, 0, 0,
                                         created);
        }
        if (child == NULL || child->type != ZDT_DIR) {
            return NULL;
        }
        dir = child;
    }
    return (dir == vfs_root()) ? NULL : dir;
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
    if (node->device == VFS_DEVICE_RAMDISK) {
        return ramdisk_read(off, buf, len);
    }
    if (node->device >= VFS_DEVICE_PROC_UPTIME &&
        node->device <= VFS_DEVICE_PROC_CMDLINE) {
        char contents[512];
        size_t total = proc_contents(node->device, contents, sizeof(contents));
        if (off >= total) return 0;
        size_t avail = total - (size_t)off;
        if (len > avail) len = avail;
        memcpy(buf, contents + off, len);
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

int64_t vfs_write_node(struct vfs_node *node, uint64_t off, const void *buf,
                       size_t len)
{
    if (node == NULL || (buf == NULL && len != 0)) return -ZE_INVAL;
    if (node->type != ZDT_FILE) return -ZE_ISDIR;
    if (!node->writable) return -ZE_ROFS;
    if (node->mount != NULL && node->mount->ops != NULL &&
        node->mount->ops->write != NULL) {
        return node->mount->ops->write(node, off, buf, len);
    }
    if (node->device == VFS_DEVICE_RAMDISK) {
        return ramdisk_write(off, buf, len);
    }
    if (len == 0) return 0;
    if (off > 1024 * 1024ULL || len > 1024 * 1024ULL - off) return -ZE_NOSPC;
    uint64_t end = off + len;
    if (end > node->capacity) {
        uint64_t capacity = node->capacity ? node->capacity : 64;
        while (capacity < end) capacity *= 2;
        if (capacity > 1024 * 1024ULL) capacity = 1024 * 1024ULL;
        uint8_t *data = kmalloc((size_t)capacity);
        if (data == NULL) return -ZE_NOMEM;
        if (node->size != 0) memcpy(data, node->data, (size_t)node->size);
        if (capacity > node->size) memset(data + node->size, 0, (size_t)(capacity - node->size));
        if (node->data_owned && node->data != NULL) kfree((void *)node->data);
        node->data = data;
        node->capacity = capacity;
        node->data_owned = 1;
    }
    memcpy((uint8_t *)node->data + off, buf, len);
    if (end > node->size) node->size = end;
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
