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
#include <zeros/syscall.h>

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

static int zerofs_add_path(const char *path, uint32_t type,
                           const uint8_t *data, uint64_t size)
{
    struct vfs_node *root = vfs_root();
    struct vfs_node *dir = root;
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
            if (vfs_add_node(dir, comp, type,
                             type == ZDT_FILE ? data : NULL,
                             type == ZDT_FILE ? size : 0, 0) == NULL) {
                return -ZE_NOMEM;
            }
            return 0;
        }

        if (child == NULL) {
            child = vfs_add_node(dir, comp, ZDT_DIR, NULL, 0, 0);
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

        int rc = zerofs_add_path(path, type, data, data_len);
        if (rc != 0) {
            kpanic("zerofs: cannot add %s (error %d)", path, rc);
        }
    }

    uint32_t nodes = 0, dirs = 0, files = 0;
    vfs_stats(&nodes, &dirs, &files);
    kprintf("[vfs] Zerofs initramfs: %u dirs, %u files (%u nodes, %lu bytes)\n",
            dirs, files, nodes, (uint64_t)len);
}
