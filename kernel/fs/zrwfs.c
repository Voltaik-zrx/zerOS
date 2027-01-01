/*
 * ZRWFS: small writable disk filesystem backed by the block layer.
 *
 * The partition image is loaded once into kernel memory; VFS file data
 * points directly into its fixed 3584-byte slots. Metadata and touched
 * data sectors are written back to the block device on every mutation so
 * a remount sees the same files. Flat root directory, 16 files.
 */

#include <zerox/vfs.h>
#include <zerox/zrwfs.h>
#include <zerox/block.h>
#include <zerox/ata.h>
#include <zerox/kheap.h>
#include <zerox/string.h>
#include <zerox/kprintf.h>
#include <zeros/syscall.h>

struct zrwfs_mount {
    struct vfs_fs_mount vfs;
    struct block_device *dev;
    uint8_t *image;
    uint32_t part_lba;
    uint32_t total_blocks;
    uint32_t file_count;
    /* Live VFS nodes per slot; keeps unlinked-but-open slots from reuse. */
    uint32_t slot_refs[ZRWFS_ENTRY_COUNT];
    struct zrwfs_mount *next;
};

/* Mounts have no unmount path, so successful entries stay registered. */
static struct zrwfs_mount *zrwfs_mounts;

static int mount_reserve(struct zrwfs_mount *m)
{
    for (struct zrwfs_mount *it = zrwfs_mounts; it != NULL; it = it->next) {
        if (it->dev == m->dev && it->part_lba == m->part_lba) {
            return -ZE_BUSY;
        }
    }
    m->next = zrwfs_mounts;
    zrwfs_mounts = m;
    return 0;
}

static void mount_release(struct zrwfs_mount *m)
{
    struct zrwfs_mount **link = &zrwfs_mounts;
    while (*link != NULL && *link != m) {
        link = &(*link)->next;
    }
    if (*link == m) {
        *link = m->next;
    }
    kfree(m->image);
    kfree(m);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint8_t *entry_at(struct zrwfs_mount *m, uint32_t slot)
{
    return m->image + ZRWFS_ENTRY_TABLE_LBA * ZRWFS_BLOCK_SIZE +
           (size_t)slot * ZRWFS_ENTRY_SIZE;
}

static uint8_t *slot_data(struct zrwfs_mount *m, uint32_t slot)
{
    return m->image + (ZRWFS_DATA_START + slot * ZRWFS_ENTRY_SECTORS) *
           ZRWFS_BLOCK_SIZE;
}

static uint32_t entry_type(const uint8_t *e)
{
    return le32(e + 32);
}

static uint32_t entry_size(const uint8_t *e)
{
    return le32(e + 40);
}

static void entry_set_size(uint8_t *e, uint32_t size)
{
    put_le32(e + 40, size);
}

static const char *entry_name(const uint8_t *e)
{
    return (const char *)e;
}

static int name_valid(const char *name)
{
    if (name == NULL || name[0] == '\0') {
        return 0;
    }
    size_t len = strlen(name);
    if (len >= ZEROS_NAME_MAX || len >= 32) {
        return 0;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        if (name[i] == '/') {
            return 0;
        }
    }
    return 1;
}

static int flush_metadata(struct zrwfs_mount *m)
{
    return block_write(m->dev, m->part_lba + ZRWFS_ENTRY_TABLE_LBA,
                       ZRWFS_ENTRY_TABLE_SECTORS,
                       m->image + ZRWFS_ENTRY_TABLE_LBA * ZRWFS_BLOCK_SIZE) == 0
               ? 0 : -ZE_IO;
}

static int flush_slot(struct zrwfs_mount *m, uint32_t slot)
{
    return block_write(m->dev,
                       m->part_lba + ZRWFS_DATA_START +
                           slot * ZRWFS_ENTRY_SECTORS,
                       ZRWFS_ENTRY_SECTORS, slot_data(m, slot)) == 0
               ? 0 : -ZE_IO;
}

static int flush_slot_range(struct zrwfs_mount *m, uint32_t slot,
                            uint64_t start, uint64_t end)
{
    if (end <= start) {
        return 0;
    }
    uint32_t first = (uint32_t)(start / ZRWFS_BLOCK_SIZE);
    uint32_t last = (uint32_t)((end - 1) / ZRWFS_BLOCK_SIZE);
    if (last >= ZRWFS_ENTRY_SECTORS) {
        last = ZRWFS_ENTRY_SECTORS - 1;
    }
    return block_write(m->dev,
                       m->part_lba + ZRWFS_DATA_START +
                           slot * ZRWFS_ENTRY_SECTORS + first,
                       last - first + 1,
                       slot_data(m, slot) + first * ZRWFS_BLOCK_SIZE) == 0
               ? 0 : -ZE_IO;
}

static struct vfs_node *zrwfs_create(struct vfs_node *dir, const char *name)
{
    if (dir == NULL || dir->mount == NULL || name_valid(name) == 0) {
        return NULL;
    }
    struct zrwfs_mount *m = (struct zrwfs_mount *)dir->mount->state;
    if (m == NULL) {
        return NULL;
    }
    for (uint32_t slot = 0; slot < ZRWFS_ENTRY_COUNT; slot++) {
        const uint8_t *e = entry_at(m, slot);
        if (entry_type(e) != 0 && strcmp(entry_name(e), name) == 0) {
            return NULL;
        }
    }
    int free_slot = -1;
    for (uint32_t slot = 0; slot < ZRWFS_ENTRY_COUNT; slot++) {
        if (entry_type(entry_at(m, slot)) == 0 &&
            m->slot_refs[slot] == 0) {
            free_slot = (int)slot;
            break;
        }
    }
    if (free_slot < 0) {
        return NULL;
    }
    uint32_t slot = (uint32_t)free_slot;
    uint8_t *data = slot_data(m, slot);
    memset(data, 0, ZRWFS_FILE_MAX);
    if (flush_slot(m, slot) != 0) {
        return NULL;
    }
    uint8_t *e = entry_at(m, slot);
    memset(e, 0, ZRWFS_ENTRY_SIZE);
    memcpy(e, name, strlen(name) + 1);
    put_le32(e + 32, 1);
    put_le32(e + 36, 0xFFFFFFFFu); /* parent: mount root */
    put_le32(e + 40, 0);
    put_le32(e + 44, 0);
    if (flush_metadata(m) != 0) {
        memset(e, 0, ZRWFS_ENTRY_SIZE);
        return NULL;
    }
    struct vfs_node *node =
        vfs_add_node(dir, name, ZDT_FILE, data, 0, 1);
    if (node == NULL) {
        memset(e, 0, ZRWFS_ENTRY_SIZE);
        (void)flush_metadata(m);
        return NULL;
    }
    node->mount = &m->vfs;
    node->fs_index = slot + 1;
    node->capacity = ZRWFS_FILE_MAX;
    m->slot_refs[slot] = 1;
    m->file_count++;
    return node;
}

static int64_t zrwfs_write(struct vfs_node *node, uint64_t off,
                           const void *buf, size_t len)
{
    if (node == NULL || (buf == NULL && len != 0) || node->mount == NULL ||
        node->fs_index == 0) {
        return -ZE_INVAL;
    }
    struct zrwfs_mount *m = (struct zrwfs_mount *)node->mount->state;
    uint32_t slot = node->fs_index - 1;
    if (m == NULL || slot >= ZRWFS_ENTRY_COUNT) {
        return -ZE_INVAL;
    }
    if (off > ZRWFS_FILE_MAX || (uint64_t)len > ZRWFS_FILE_MAX - off) {
        return -ZE_NOSPC;
    }
    if (len == 0) {
        return 0;
    }
    uint8_t *data = slot_data(m, slot);
    uint64_t old_size = node->size;
    if (off > old_size) {
        memset(data + old_size, 0, (size_t)(off - old_size));
    }
    memcpy(data + off, buf, len);
    uint64_t end = off + len;
    uint64_t new_size = end > old_size ? end : old_size;

    uint64_t dirty_start = (off > old_size) ? old_size : off;
    if (flush_slot_range(m, slot, dirty_start, end) != 0) {
        return -ZE_IO;
    }
    uint8_t *e = entry_at(m, slot);
    entry_set_size(e, (uint32_t)new_size);
    if (flush_metadata(m) != 0) {
        return -ZE_IO;
    }
    node->size = new_size;
    return (int64_t)len;
}

static int zrwfs_truncate(struct vfs_node *node)
{
    if (node == NULL || node->mount == NULL || node->fs_index == 0) {
        return -ZE_INVAL;
    }
    struct zrwfs_mount *m = (struct zrwfs_mount *)node->mount->state;
    uint32_t slot = node->fs_index - 1;
    if (m == NULL || slot >= ZRWFS_ENTRY_COUNT) {
        return -ZE_INVAL;
    }
    memset(slot_data(m, slot), 0, ZRWFS_FILE_MAX);
    if (flush_slot(m, slot) != 0) {
        return -ZE_IO;
    }
    uint8_t *e = entry_at(m, slot);
    entry_set_size(e, 0);
    if (flush_metadata(m) != 0) {
        return -ZE_IO;
    }
    node->size = 0;
    return 0;
}

static struct zrwfs_mount *zrwfs_node_mount(struct vfs_node *node,
                                            uint32_t *slot_out)
{
    if (node == NULL || node->mount == NULL || node->fs_index == 0 ||
        node->fs_index > ZRWFS_ENTRY_COUNT) {
        return NULL;
    }
    struct zrwfs_mount *m = (struct zrwfs_mount *)node->mount->state;
    if (m == NULL) {
        return NULL;
    }
    *slot_out = node->fs_index - 1;
    return m;
}

static int zrwfs_unlink(struct vfs_node *node)
{
    uint32_t slot = 0;
    struct zrwfs_mount *m = zrwfs_node_mount(node, &slot);
    if (m == NULL) {
        return -ZE_INVAL;
    }
    uint8_t *e = entry_at(m, slot);
    if (entry_type(e) == 0) {
        return -ZE_NOENT;
    }
    uint8_t saved[ZRWFS_ENTRY_SIZE];
    memcpy(saved, e, sizeof(saved));
    memset(e, 0, ZRWFS_ENTRY_SIZE);
    if (flush_metadata(m) != 0) {
        memcpy(e, saved, sizeof(saved));
        return -ZE_IO;
    }
    if (m->file_count > 0) {
        m->file_count--;
    }
    return 0;
}

static int zrwfs_rename(struct vfs_node *source, struct vfs_node *target,
                        const char *new_name)
{
    uint32_t src_slot = 0, dst_slot = 0;
    struct zrwfs_mount *m = zrwfs_node_mount(source, &src_slot);
    if (m == NULL || name_valid(new_name) == 0) {
        return -ZE_INVAL;
    }
    if (target != NULL) {
        struct zrwfs_mount *tm = zrwfs_node_mount(target, &dst_slot);
        if (tm != m) {
            return -ZE_INVAL;
        }
        if (target == source) {
            return 0;
        }
    }
    uint8_t *src = entry_at(m, src_slot);
    if (entry_type(src) == 0) {
        return -ZE_NOENT;
    }
    uint8_t *dst = target != NULL ? entry_at(m, dst_slot) : NULL;
    if (dst != NULL && entry_type(dst) == 0) {
        return -ZE_NOENT;
    }
    uint8_t saved_src[ZRWFS_ENTRY_SIZE];
    uint8_t saved_dst[ZRWFS_ENTRY_SIZE];
    memcpy(saved_src, src, sizeof(saved_src));
    if (dst != NULL) {
        memcpy(saved_dst, dst, sizeof(saved_dst));
    }
    memset(src, 0, 32);
    memcpy(src, new_name, strlen(new_name) + 1);
    if (dst != NULL) {
        memset(dst, 0, ZRWFS_ENTRY_SIZE);
    }
    if (flush_metadata(m) != 0) {
        memcpy(src, saved_src, sizeof(saved_src));
        if (dst != NULL) {
            memcpy(dst, saved_dst, sizeof(saved_dst));
        }
        return -ZE_IO;
    }
    if (dst != NULL && m->file_count > 0) {
        m->file_count--;
    }
    return 0;
}

static void zrwfs_release(struct vfs_node *node)
{
    uint32_t slot = 0;
    struct zrwfs_mount *m = zrwfs_node_mount(node, &slot);
    if (m != NULL && m->slot_refs[slot] > 0) {
        m->slot_refs[slot]--;
    }
}

static const struct vfs_fs_ops zrwfs_ops = {
    .create = zrwfs_create,
    .write = zrwfs_write,
    .truncate = zrwfs_truncate,
    .unlink = zrwfs_unlink,
    .rename = zrwfs_rename,
    .release = zrwfs_release,
};

static int validate_superblock(const uint8_t *img, uint32_t part_sectors)
{
    if (memcmp(img, ZRWFS_MAGIC, 8) != 0 ||
        le32(img + 8) != ZRWFS_VERSION ||
        le32(img + 12) != ZRWFS_BLOCK_SIZE ||
        le32(img + 16) != part_sectors ||
        le32(img + 20) != ZRWFS_ENTRY_COUNT ||
        le32(img + 24) != ZRWFS_ENTRY_SECTORS ||
        le32(img + 28) != ZRWFS_DATA_START ||
        le32(img + 32) != ZRWFS_ENTRY_TABLE_LBA ||
        le32(img + 36) != ZRWFS_ENTRY_TABLE_SECTORS ||
        part_sectors < ZRWFS_MIN_BLOCKS ||
        part_sectors > ZRWFS_MAX_BLOCKS) {
        return -ZE_INVAL;
    }
    return 0;
}

int zrwfs_mount_disk(int drive, uint32_t part_lba, uint32_t part_sectors,
                     const char *mountpoint)
{
    if (part_sectors == 0 || drive < 0 || drive >= ATA_MAX_DRIVES) {
        return -ZE_INVAL;
    }
    int check = vfs_mount_check(mountpoint);
    if (check != 0) {
        return check;
    }
    char block_name[BLOCK_NAME_MAX] = "ata0";
    block_name[3] = (char)('0' + drive);
    struct block_device *dev = block_find(block_name);
    if (dev == NULL) {
        return -ZE_NOENT;
    }
    struct zrwfs_mount *m = kzalloc(sizeof(*m));
    if (m == NULL) {
        return -ZE_NOMEM;
    }
    m->dev = dev;
    m->part_lba = part_lba;
    int reserve = mount_reserve(m);
    if (reserve != 0) {
        kfree(m);
        return reserve;
    }
    uint32_t bytes = part_sectors * ZRWFS_BLOCK_SIZE;
    m->image = kmalloc(bytes);
    if (m->image == NULL) {
        mount_release(m);
        return -ZE_NOMEM;
    }
    if (block_read(dev, part_lba, part_sectors, m->image) != 0) {
        mount_release(m);
        return -ZE_IO;
    }
    if (validate_superblock(m->image, part_sectors) != 0) {
        mount_release(m);
        return -ZE_INVAL;
    }
    m->total_blocks = part_sectors;
    m->vfs.ops = &zrwfs_ops;
    m->vfs.state = m;

    struct vfs_node *created = NULL;
    struct vfs_node *base = vfs_ensure_mount_dir(mountpoint, &created);
    if (base == NULL) {
        vfs_rollback_nodes(created);
        mount_release(m);
        return -ZE_INVAL;
    }
    for (uint32_t slot = 0; slot < ZRWFS_ENTRY_COUNT; slot++) {
        uint8_t *e = entry_at(m, slot);
        uint32_t type = entry_type(e);
        if (type == 0) {
            continue;
        }
        if (type != 1) {
            vfs_rollback_nodes(created);
            mount_release(m);
            return -ZE_INVAL;
        }
        const char *name = entry_name(e);
        size_t nlen = 0;
        while (nlen < 32 && name[nlen] != '\0') {
            nlen++;
        }
        if (nlen == 0 || nlen >= 32 || name_valid(name) == 0 ||
            entry_size(e) > ZRWFS_FILE_MAX) {
            vfs_rollback_nodes(created);
            mount_release(m);
            return -ZE_INVAL;
        }
        struct vfs_node *node =
            vfs_add_node_tracked(base, name, ZDT_FILE, slot_data(m, slot),
                                 entry_size(e), 1, &created);
        if (node == NULL) {
            vfs_rollback_nodes(created);
            mount_release(m);
            return -ZE_INVAL;
        }
        node->mount = &m->vfs;
        node->fs_index = slot + 1;
        node->capacity = ZRWFS_FILE_MAX;
        m->slot_refs[slot] = 1;
        m->file_count++;
    }
    base->mount = &m->vfs;
    base->fs_index = 0;
    int reg = vfs_mount_register(mountpoint);
    if (reg != 0) {
        /* The path was checked early; this only triggers on a race. */
        base->mount = NULL;
        vfs_rollback_nodes(created);
        mount_release(m);
        return reg;
    }
    vfs_commit_nodes(created);
    kprintf("[vfs] mounted ZRWFS at %s (%u sectors, %u files)\n",
            mountpoint, (uint32_t)part_sectors, (uint32_t)m->file_count);
    return 0;
}
