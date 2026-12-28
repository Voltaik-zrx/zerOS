/*
 * Zerofs: read-only, byte-packed initramfs image parser.
 *
 * Image layout (little-endian):
 *   u8  magic[8]   "ZEROFS1\0"
 *   u32 version    must be 1
 *   u32 entries    number of directory/file entries
 *   entries repeated:
 *     u32 type     1 = directory, 2 = file
 *     u32 path_len length of path bytes (no NUL, starts with '/')
 *     u32 data_len file bytes (0 for directories)
 *     u8  path[path_len]
 *     u8  data[data_len]
 *
 * File data pointers refer directly into the embedded image in kernel memory;
 * the zero-copy nodes are read-only.
 */

#include <zerox/vfs.h>
#include <zerox/string.h>
#include <zerox/kprintf.h>
#include <zerox/kheap.h>
#include <zerox/ata.h>
#include <zerox/block.h>
#include <zeros/abi.h>
#include <zeros/syscall.h>

#define DISK_MOUNT_MAX_SECTORS 128
#define MOUNT_MAX 16

static char mounted_paths[MOUNT_MAX][ZEROS_PATH_MAX];
static uint32_t mounted_path_count;

static int mountpoint_in_use(const char *mountpoint)
{
    for (uint32_t i = 0; i < mounted_path_count; i++) {
        if (strcmp(mounted_paths[i], mountpoint) == 0) {
            return 1;
        }
    }
    return 0;
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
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

/* Create (or return) the directory `name` under `dir`. */
static struct vfs_node *ensure_dir(struct vfs_node *dir, const char *name,
                                   struct vfs_node **created)
{
    struct vfs_node *child = find_child(dir, name);
    if (child != NULL) {
        return (child->type == ZDT_DIR) ? child : NULL;
    }
    return vfs_add_node_tracked(dir, name, ZDT_DIR, NULL, 0, 0, created);
}

/* Resolve or create a slash-separated mountpoint path under the root. */
static struct vfs_node *ensure_mount_dir(const char *mountpoint,
                                         struct vfs_node **created)
{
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
        dir = ensure_dir(dir, comp, created);
        if (dir == NULL) {
            return NULL;
        }
    }
    return (dir == vfs_root()) ? NULL : dir;
}

/* Add one image entry path relative to `base` (mount init uses the
 * mountpoint directory instead of the VFS root). */
static int add_path_at(struct vfs_node *base, const char *path,
                       uint32_t type, const uint8_t *data, uint64_t size,
                       struct vfs_node **created)
{
    struct vfs_node *dir = base;
    const char *p = path;

    while (*p == '/') {
        p++;
    }
    if (*p == '\0') {
        return -ZE_INVAL;
    }

    for (;;) {
        const char *start = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        size_t len = (size_t)(p - start);
        if (len == 0 || len >= ZEROS_NAME_MAX) {
            return -ZE_NAMETOOLONG;
        }
        char comp[ZEROS_NAME_MAX];
        memcpy(comp, start, len);
        comp[len] = '\0';

        int is_last = (*p == '\0');
        struct vfs_node *child = find_child(dir, comp);
        if (is_last) {
            if (child != NULL) {
                /* A directory may have been created implicitly by a child. */
                if (type == ZDT_DIR && child->type == ZDT_DIR) {
                    return 0;
                }
                return -ZE_EXIST;
            }
            struct vfs_node *added = created != NULL
                ? vfs_add_node_tracked(dir, comp, type,
                                       type == ZDT_FILE ? data : NULL,
                                       type == ZDT_FILE ? size : 0, 0,
                                       created)
                : vfs_add_node(dir, comp, type,
                               type == ZDT_FILE ? data : NULL,
                               type == ZDT_FILE ? size : 0, 0);
            if (added == NULL) {
                return -ZE_NOMEM;
            }
            return 0;
        }

        if (child == NULL) {
            child = created != NULL
                ? vfs_add_node_tracked(dir, comp, ZDT_DIR, NULL, 0, 0,
                                       created)
                : vfs_add_node(dir, comp, ZDT_DIR, NULL, 0, 0);
            if (child == NULL) {
                return -ZE_NOMEM;
            }
        } else if (child->type != ZDT_DIR) {
            return -ZE_NOTDIR;
        }
        dir = child;
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            return -ZE_INVAL;
        }
    }
}

void zerofs_init(const uint8_t *image, size_t len)
{
    vfs_init();

    if (image == NULL || len < 16 ||
        memcmp(image, "ZEROFS1\0", 8) != 0) {
        kpanic("zerofs: invalid initramfs image");
    }
    uint32_t version = rd32(image + 8);
    uint32_t entries = rd32(image + 12);
    if (version != 1) {
        kpanic("zerofs: unsupported image version %u", version);
    }

    size_t off = 16;
    for (uint32_t i = 0; i < entries; i++) {
        if (off + 12 > len) {
            kpanic("zerofs: truncated entry header %u", i);
        }
        uint32_t type = rd32(image + off);
        uint32_t path_len = rd32(image + off + 4);
        uint32_t data_len = rd32(image + off + 8);
        off += 12;

        if ((type != ZDT_DIR && type != ZDT_FILE) ||
            path_len == 0 || path_len > ZEROS_PATH_MAX ||
            path_len > len - off) {
            kpanic("zerofs: invalid entry %u metadata", i);
        }
        char path[ZEROS_PATH_MAX + 1];
        memcpy(path, image + off, path_len);
        path[path_len] = '\0';
        off += path_len;

        if (data_len > len - off) {
            kpanic("zerofs: truncated data for %s", path);
        }
        const uint8_t *data = image + off;
        off += data_len;
        if (type == ZDT_DIR && data_len != 0) {
            kpanic("zerofs: directory %s has data", path);
        }
        if (path[0] != '/') {
            kpanic("zerofs: relative path in image: %s", path);
        }

        int rc = add_path_at(vfs_root(), path, type, data, data_len, NULL);
        if (rc != 0) {
            kpanic("zerofs: cannot add %s (error %d)", path, rc);
        }
    }

    uint32_t nodes = 0, dirs = 0, files = 0;
    vfs_stats(&nodes, &dirs, &files);
    kprintf("[vfs] Zerofs initramfs: %u dirs, %u files (%u nodes, %lu bytes)\n",
            dirs, files, nodes, (uint64_t)len);
}

/*
 * Mount a memory-resident Zerofs image at the given directory. Unlike the
 * initramfs path this is optional: a bad image returns an error instead of
 * panicking. The image buffer must stay alive (file data points into it).
 */
int zerofs_mount_image(const uint8_t *image, size_t len, const char *mountpoint)
{
    if (image == NULL || len < 16 || mountpoint == NULL ||
        mountpoint[0] != '/' || memcmp(image, "ZEROFS1\0", 8) != 0) {
        return -ZE_INVAL;
    }
    uint32_t version = rd32(image + 8);
    uint32_t entries = rd32(image + 12);
    if (version != 1) {
        return -ZE_INVAL;
    }

    struct vfs_node *created = NULL;
    struct vfs_node *base = ensure_mount_dir(mountpoint, &created);
    if (base == NULL) {
        vfs_rollback_nodes(created);
        return -ZE_INVAL;
    }

    size_t off = 16;
    for (uint32_t i = 0; i < entries; i++) {
        if (len - off < 12) {
            goto invalid_image;
        }
        uint32_t type = rd32(image + off);
        uint32_t path_len = rd32(image + off + 4);
        uint32_t data_len = rd32(image + off + 8);
        off += 12;

        if ((type != ZDT_DIR && type != ZDT_FILE) ||
            path_len == 0 || path_len > ZEROS_PATH_MAX ||
            path_len > len - off) {
            goto invalid_image;
        }
        char path[ZEROS_PATH_MAX + 1];
        memcpy(path, image + off, path_len);
        path[path_len] = '\0';
        off += path_len;

        if (data_len > len - off ||
            (type == ZDT_DIR && data_len != 0) || path[0] != '/') {
            goto invalid_image;
        }
        const uint8_t *data = image + off;
        off += data_len;

        int rc = add_path_at(base, path, type, data, data_len, &created);
        if (rc != 0) {
            vfs_rollback_nodes(created);
            return rc;
        }
    }

    vfs_commit_nodes(created);
    kprintf("[vfs] mounted disk Zerofs at %s (%lu bytes image)\n",
            mountpoint, (uint64_t)len);
    return 0;

invalid_image:
    vfs_rollback_nodes(created);
    return -ZE_INVAL;
}

/*
 * Read a disk partition into kernel memory and mount it as Zerofs. The
 * partition bytes are copied once and stay allocated for the VFS lifetime.
 */
int zerofs_mount_disk(int drive, uint32_t part_lba, uint32_t part_sectors,
                      const char *mountpoint)
{
    if (part_sectors == 0 || mountpoint == NULL || mountpoint[0] != '/') {
        return -ZE_INVAL;
    }
    if (mountpoint_in_use(mountpoint)) {
        return -ZE_EXIST;
    }
    if (mounted_path_count >= MOUNT_MAX) {
        return -ZE_NOSPC;
    }
    if (strlen(mountpoint) >= ZEROS_PATH_MAX) {
        return -ZE_NAMETOOLONG;
    }
    struct vfs_node *existing = NULL;
    if (vfs_lookup(vfs_root(), mountpoint, &existing) == 0) {
        return -ZE_EXIST;
    }
    if (part_sectors > DISK_MOUNT_MAX_SECTORS) {
        part_sectors = DISK_MOUNT_MAX_SECTORS;   /* 64 KiB is plenty for now */
    }
    if (drive < 0 || drive >= ATA_MAX_DRIVES) {
        return -ZE_INVAL;
    }
    char block_name[BLOCK_NAME_MAX] = "ata0";
    block_name[3] = (char)('0' + drive);
    struct block_device *bdev = block_find(block_name);
    if (bdev == NULL) {
        return -ZE_NOENT;
    }
    uint8_t *buf = kmalloc(part_sectors * 512u);
    if (buf == NULL) {
        return -ZE_NOMEM;
    }
    int read_rc = block_read(bdev, part_lba, part_sectors, buf);
    if (read_rc != 0) {
        kfree(buf);
        return -ZE_IO;
    }
    int rc = zerofs_mount_image(buf, part_sectors * 512u, mountpoint);
    if (rc != 0) {
        kfree(buf);
    } else {
        strcpy(mounted_paths[mounted_path_count++], mountpoint);
    }
    return rc;
}

int zerofs_mount_partition(int drive, int partition, const char *mountpoint)
{
    if (drive < 0 || drive >= ATA_MAX_DRIVES || partition < 1 ||
        partition > ATA_MAX_PARTITIONS ||
        mountpoint == NULL) {
        return -ZE_INVAL;
    }
    uint32_t lba = 0;
    uint32_t sectors = 0;
    uint8_t type = 0;
    if (ata_get_partition(drive, partition - 1, &lba, &sectors, &type) != 0) {
        return -ZE_NOENT;
    }
    if (type == 0x05 || type == 0x0F || type == 0xEE) {
        return -ZE_INVAL;
    }
    return zerofs_mount_disk(drive, lba, sectors, mountpoint);
}

/* Scan the MBR of the first present ATA disk and mount the first Linux-type
 * (or first non-empty non-extended) partition at the mountpoint. */
int zerofs_mount_first_partition(const char *mountpoint)
{
    for (int d = 0; d < ATA_MAX_DRIVES; d++) {
        struct ata_dev *dev = ata_drive(d);
        if (dev == NULL || dev->atapi) {
            continue;
        }
        uint32_t best_lba = 0;
        uint32_t best_sectors = 0;
        int partition_count = ata_partition_count(d);
        for (int i = 0; i < partition_count; i++) {
            uint32_t lba = 0;
            uint32_t sectors = 0;
            uint8_t type = 0;
            if (ata_get_partition(d, i, &lba, &sectors, &type) != 0) {
                continue;
            }
            if (type == 0x05 || type == 0x0F || type == 0xEE) {
                continue;              /* extended or GPT protective: skip */
            }
            if (type == 0x83) {
                best_lba = lba;
                best_sectors = sectors;
                break;                /* prefer a Linux partition */
            }
            if (best_lba == 0) {
                best_lba = lba;
                best_sectors = sectors;
            }
        }
        if (best_lba == 0) {
            return -ZE_NOENT;
        }
        return zerofs_mount_disk(d, best_lba, best_sectors, mountpoint);
    }
    return -ZE_NOENT;
}
