#ifndef ZEROX_VFS_H
#define ZEROX_VFS_H

#include <zerox/types.h>
#include <zeros/syscall.h>

enum vfs_device {
    VFS_DEVICE_NONE = 0,
    VFS_DEVICE_NULL,
    VFS_DEVICE_ZERO,
    VFS_DEVICE_PROC_UPTIME,
    VFS_DEVICE_PROC_MEMINFO,
    VFS_DEVICE_PROC_PARTITIONS,
    VFS_DEVICE_PROC_CMDLINE,
    VFS_DEVICE_RAMDISK,
};

struct vfs_node;
struct vfs_fs_mount;

struct vfs_fs_ops {
    /* Create a file in a mounted directory (NULL on error). */
    struct vfs_node *(*create)(struct vfs_node *dir, const char *name);
    /* Write file bytes; applies filesystem persistence rules. */
    int64_t (*write)(struct vfs_node *node, uint64_t off, const void *buf,
                     size_t len);
    /* Truncate an existing file to zero bytes. */
    int (*truncate)(struct vfs_node *node);
    /* Remove a mounted file from the filesystem namespace. */
    int (*unlink)(struct vfs_node *node);
    /* Rename a mounted file within its directory; target may be NULL. */
    int (*rename)(struct vfs_node *source, struct vfs_node *target,
                  const char *new_name);
    /* Release filesystem-private state for a detached node. */
    void (*release)(struct vfs_node *node);
};

struct vfs_fs_mount {
    const struct vfs_fs_ops *ops;
    void *state;
};

struct vfs_node {
    char name[ZEROS_NAME_MAX];
    uint32_t type;              /* ZDT_DIR / ZDT_FILE */
    uint32_t writable;
    uint32_t device;
    uint32_t owner_uid;         /* creator uid, 0 for boot-created nodes */
    uint32_t owner_pid;         /* creator pid, 0 for boot-created nodes */
    const uint8_t *data;        /* file bytes (read-only image or ramfs) */
    uint64_t size;
    uint64_t capacity;
    uint32_t data_owned;
    struct vfs_fs_mount *mount; /* owning filesystem, if any */
    uint32_t fs_index;          /* filesystem-private node handle */
    struct vfs_node *parent;
    struct vfs_node *children;
    struct vfs_node *next;
    struct vfs_node *txn_next; /* temporary link for atomic VFS mutations */
    uint32_t open_refs;         /* live struct file references */
    uint32_t unlinked;          /* detached from tree but still referenced */
};

void vfs_init(void);
void devfs_init(void);
void procfs_init(void);
void vfs_set_cmdline(const char *cmdline);
void ramfs_init(void);
void zerofs_init(const uint8_t *image, size_t len);
int zerofs_mount_image(const uint8_t *image, size_t len, const char *mountpoint);
int zerofs_mount_disk(int drive, uint32_t part_lba, uint32_t part_sectors,
                      const char *mountpoint);
int zerofs_mount_partition(int drive, int partition, const char *mountpoint);
int zerofs_mount_first_partition(const char *mountpoint);
int zrwfs_mount_disk(int drive, uint32_t part_lba, uint32_t part_sectors,
                     const char *mountpoint);
int vfs_mount_partition(int drive, int partition, const char *mountpoint);
int vfs_mount_check(const char *mountpoint);
int vfs_mount_register(const char *mountpoint);
struct vfs_node *vfs_ensure_mount_dir(const char *mountpoint,
                                      struct vfs_node **created);
struct vfs_node *vfs_root(void);
struct vfs_node *vfs_add_node(struct vfs_node *dir, const char *name,
                              uint32_t type, const uint8_t *data,
                              uint64_t size, uint32_t writable);
struct vfs_node *vfs_add_node_tracked(struct vfs_node *dir, const char *name,
                                      uint32_t type, const uint8_t *data,
                                      uint64_t size, uint32_t writable,
                                      struct vfs_node **created);
void vfs_commit_nodes(struct vfs_node *created);
void vfs_rollback_nodes(struct vfs_node *created);
int vfs_lookup(struct vfs_node *base, const char *path, struct vfs_node **out);
struct vfs_node *vfs_create_file(struct vfs_node *parent, const char *name);
int vfs_truncate_node(struct vfs_node *node);
void vfs_settle_unlinked_node(struct vfs_node *node);
int64_t vfs_read_node(struct vfs_node *node, uint64_t off, void *buf, size_t len);
int64_t vfs_write_node(struct vfs_node *node, uint64_t off, const void *buf,
                       size_t len);
long vfs_build_path(struct vfs_node *node, char *buf, size_t cap);
void vfs_stats(uint32_t *nodes, uint32_t *dirs, uint32_t *files);

#endif
