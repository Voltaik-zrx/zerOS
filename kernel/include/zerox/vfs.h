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
    VFS_DEVICE_RAMDISK,
};

struct vfs_node {
    char name[ZEROS_NAME_MAX];
    uint32_t type;              /* ZDT_DIR / ZDT_FILE */
    uint32_t writable;
    uint32_t device;
    const uint8_t *data;        /* file bytes (read-only image or ramfs) */
    uint64_t size;
    uint64_t capacity;
    uint32_t data_owned;
    struct vfs_node *parent;
    struct vfs_node *children;
    struct vfs_node *next;
    struct vfs_node *txn_next; /* temporary link for atomic VFS mutations */
};

void vfs_init(void);
void devfs_init(void);
void procfs_init(void);
void ramfs_init(void);
void zerofs_init(const uint8_t *image, size_t len);
int zerofs_mount_image(const uint8_t *image, size_t len, const char *mountpoint);
int zerofs_mount_disk(int drive, uint32_t part_lba, uint32_t part_sectors,
                      const char *mountpoint);
int zerofs_mount_partition(int drive, int partition, const char *mountpoint);
int zerofs_mount_first_partition(const char *mountpoint);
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
int64_t vfs_read_node(struct vfs_node *node, uint64_t off, void *buf, size_t len);
int64_t vfs_write_node(struct vfs_node *node, uint64_t off, const void *buf,
                       size_t len);
long vfs_build_path(struct vfs_node *node, char *buf, size_t cap);
void vfs_stats(uint32_t *nodes, uint32_t *dirs, uint32_t *files);

#endif
