#include <zerox/zbash.h>
#include "zb_internal.h"
#include <zerox/kheap.h>
#include <zerox/string.h>
#include <zerox/console.h>
#include <zerox/kprintf.h>
#include <zerox/vfs.h>

/* ------------------------------------------------------------------ */
/* small helpers                                                      */
/* ------------------------------------------------------------------ */

char *zb_strdup(const char *s)
{
    return zb_strndup(s, strlen(s));
}

char *zb_strndup(const char *s, size_t n)
{
    char *p = (char *)kmalloc(n + 1);
    if (p == NULL) {
        return NULL;
    }
    if (n > 0) {
        memcpy(p, s, n);
    }
    p[n] = '\0';
    return p;
}

int zb_is_name_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

int zb_is_name_char(char c)
{
    return zb_is_name_start(c) || (c >= '0' && c <= '9');
}

int zb_is_ifs(char c)
{
    return c == ' ' || c == '\t' || c == '\n';
}

int zb_is_blank(char c)
{
    return c == ' ' || c == '\t';
}

int zb_parse_int(const char *s, int64_t *out)
{
    int neg = 0;
    uint64_t value = 0;
    int digits = 0;

    if (s == NULL) {
        return 0;
    }
    if (*s == '+' || *s == '-') {
        neg = (*s == '-');
        s++;
    }
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        while (*s != '\0') {
            char c = *s++;
            uint64_t d;
            if (c >= '0' && c <= '9') {
                d = (uint64_t)(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                d = (uint64_t)(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                d = (uint64_t)(c - 'A' + 10);
            } else {
                return 0;
            }
            value = value * 16u + d;
            digits++;
        }
        if (digits == 0) {
            return 0;
        }
    } else {
        while (*s != '\0') {
            char c = *s++;
            if (c < '0' || c > '9') {
                return 0;
            }
            value = value * 10u + (uint64_t)(c - '0');
            digits++;
        }
        if (digits == 0) {
            return 0;
        }
    }

    *out = neg ? (int64_t)(0u - value) : (int64_t)value;
    return 1;
}

/* ------------------------------------------------------------------ */
/* arena                                                              */
/* ------------------------------------------------------------------ */

#define ZB_ARENA_DEFAULT 8192u

static size_t arena_data_offset(void)
{
    return (sizeof(struct zb_arena_chunk) + 15u) & ~(size_t)15u;
}

void zb_arena_init(struct zb_arena *a)
{
    a->head = NULL;
}

void *zb_arena_alloc(struct zb_arena *a, size_t size)
{
    if (size == 0) {
        size = 1;
    }
    size = (size + 15u) & ~(size_t)15u;

    if (a->head != NULL && a->head->used + size <= a->head->size) {
        void *p = (uint8_t *)a->head + arena_data_offset() + a->head->used;
        a->head->used += size;
        return p;
    }

    size_t cap = size > ZB_ARENA_DEFAULT ? size : ZB_ARENA_DEFAULT;
    size_t total = arena_data_offset() + cap;
    struct zb_arena_chunk *c = (struct zb_arena_chunk *)kmalloc(total);
    if (c == NULL) {
        return NULL;
    }
    c->next = a->head;
    c->size = cap;
    c->used = size;
    a->head = c;
    return (uint8_t *)c + arena_data_offset();
}

char *zb_arena_strndup(struct zb_arena *a, const char *s, size_t n)
{
    char *p = (char *)zb_arena_alloc(a, n + 1);
    if (p == NULL) {
        return NULL;
    }
    if (n > 0) {
        memcpy(p, s, n);
    }
    p[n] = '\0';
    return p;
}

char *zb_arena_strdup(struct zb_arena *a, const char *s)
{
    return zb_arena_strndup(a, s, strlen(s));
}

void zb_arena_free(struct zb_arena *a)
{
    struct zb_arena_chunk *c = a->head;
    while (c != NULL) {
        struct zb_arena_chunk *next = c->next;
        kfree(c);
        c = next;
    }
    a->head = NULL;
}

/* ------------------------------------------------------------------ */
/* growable buffer                                                    */
/* ------------------------------------------------------------------ */

void zb_buf_init(struct zb_buf *b)
{
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->oom = 0;
}

void zb_buf_free(struct zb_buf *b)
{
    if (b->data != NULL) {
        kfree(b->data);
    }
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->oom = 0;
}

int zb_buf_reserve(struct zb_buf *b, size_t extra)
{
    if (b->oom) {
        return -1;
    }
    if (b->data != NULL && b->len + extra + 1 <= b->cap) {
        return 0;
    }

    size_t need = b->len + extra + 1;
    size_t cap = b->cap > 0 ? b->cap : 32;
    while (cap < need) {
        cap *= 2;
    }
    char *nd = (char *)kmalloc(cap);
    if (nd == NULL) {
        b->oom = 1;
        return -1;
    }
    if (b->data != NULL) {
        if (b->len > 0) {
            memcpy(nd, b->data, b->len);
        }
        kfree(b->data);
    }
    b->data = nd;
    b->cap = cap;
    return 0;
}

void zb_buf_putc(struct zb_buf *b, char c)
{
    if (zb_buf_reserve(b, 1) != 0) {
        return;
    }
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

void zb_buf_putn(struct zb_buf *b, const char *s, size_t n)
{
    if (n == 0) {
        return;
    }
    if (zb_buf_reserve(b, n) != 0) {
        return;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

void zb_buf_puts(struct zb_buf *b, const char *s)
{
    if (s != NULL) {
        zb_buf_putn(b, s, strlen(s));
    }
}

void zb_buf_put_u64(struct zb_buf *b, uint64_t v, unsigned base, int upper)
{
    char tmp[32];
    int n = 0;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    if (v == 0) {
        zb_buf_putc(b, '0');
        return;
    }
    while (v != 0) {
        tmp[n++] = digits[v % base];
        v /= base;
    }
    while (n > 0) {
        zb_buf_putc(b, tmp[--n]);
    }
}

void zb_buf_put_i64(struct zb_buf *b, int64_t v)
{
    uint64_t mag;
    if (v < 0) {
        zb_buf_putc(b, '-');
        mag = (uint64_t)(-(v + 1)) + 1u;
    } else {
        mag = (uint64_t)v;
    }
    zb_buf_put_u64(b, mag, 10, 0);
}

const char *zb_buf_cstr(struct zb_buf *b)
{
    if (b->data == NULL) {
        if (zb_buf_reserve(b, 0) != 0) {
            return "";
        }
        b->data[0] = '\0';
    }
    return b->data;
}

char *zb_buf_take(struct zb_buf *b, size_t *len)
{
    if (b->data == NULL) {
        if (zb_buf_reserve(b, 0) != 0) {
            return NULL;
        }
        b->data[0] = '\0';
    }
    if (len != NULL) {
        *len = b->len;
    }
    char *result = b->data;
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->oom = 0;
    return result;
}

void zb_buf_clear(struct zb_buf *b)
{
    b->len = 0;
    if (b->data != NULL) {
        b->data[0] = '\0';
    }
}

/* ------------------------------------------------------------------ */
/* field lists                                                        */
/* ------------------------------------------------------------------ */

void zb_fields_init(struct zb_fields *f)
{
    f->v = NULL;
    f->n = 0;
    f->cap = 0;
}

void zb_fields_free(struct zb_fields *f)
{
    for (int i = 0; i < f->n; i++) {
        kfree(f->v[i]);
    }
    if (f->v != NULL) {
        kfree(f->v);
    }
    f->v = NULL;
    f->n = 0;
    f->cap = 0;
}

int zb_fields_push(struct zb_fields *f, char *s)
{
    if (s == NULL) {
        return -1;
    }
    if (f->n == f->cap) {
        int ncap = f->cap > 0 ? f->cap * 2 : 8;
        char **nv = (char **)kmalloc((size_t)ncap * sizeof(char *));
        if (nv == NULL) {
            kfree(s);
            return -1;
        }
        if (f->v != NULL) {
            if (f->n > 0) {
                memcpy(nv, f->v, (size_t)f->n * sizeof(char *));
            }
            kfree(f->v);
        }
        f->v = nv;
        f->cap = ncap;
    }
    f->v[f->n++] = s;
    return 0;
}

/* ------------------------------------------------------------------ */
/* console capture                                                    */
/* ------------------------------------------------------------------ */

static void capture_sink(void *ud, char c)
{
    struct zb_buf *b = (struct zb_buf *)ud;
    if (b->len >= ZB_CAPTURE_MAX) {
        b->oom = 1;
        return;
    }
    zb_buf_putc(b, c);
}

void zb_capture_begin(struct zb_capture *c)
{
    zb_buf_init(&c->buf);
    console_push_sink(capture_sink, &c->buf);
}

char *zb_capture_end(struct zb_capture *c, size_t *len, int *oom)
{
    console_pop_sink();
    if (oom != NULL) {
        *oom = c->buf.oom;
    }
    return zb_buf_take(&c->buf, len);
}

/* ------------------------------------------------------------------ */
/* variables                                                          */
/* ------------------------------------------------------------------ */

struct zb_var *zb_var_find(struct zbash *sh, const char *name)
{
    for (struct zb_var *v = sh->vars; v != NULL; v = v->next) {
        if (strcmp(v->name, name) == 0) {
            return v;
        }
    }
    return NULL;
}

const char *zb_var_get(struct zbash *sh, const char *name)
{
    struct zb_var *v = zb_var_find(sh, name);
    return v != NULL ? v->value : NULL;
}

int zb_var_setn(struct zbash *sh, const char *name, size_t nlen, const char *value)
{
    char tmp[128];
    if (nlen == 0 || nlen >= sizeof(tmp)) {
        return -1;
    }
    memcpy(tmp, name, nlen);
    tmp[nlen] = '\0';
    return zb_var_set(sh, tmp, value);
}

int zb_var_set(struct zbash *sh, const char *name, const char *value)
{
    if (!zb_is_name_start(name[0])) {
        return -1;
    }
    for (const char *p = name + 1; *p != '\0'; p++) {
        if (!zb_is_name_char(*p)) {
            return -1;
        }
    }
    char *copy = zb_strdup(value != NULL ? value : "");
    if (copy == NULL) {
        return -1;
    }

    struct zb_var *v = zb_var_find(sh, name);
    if (v != NULL) {
        kfree(v->value);
        v->value = copy;
        return 0;
    }

    v = (struct zb_var *)kmalloc(sizeof(*v));
    if (v == NULL) {
        kfree(copy);
        return -1;
    }
    v->name = zb_strdup(name);
    if (v->name == NULL) {
        kfree(copy);
        kfree(v);
        return -1;
    }
    v->value = copy;
    v->next = sh->vars;
    sh->vars = v;
    return 0;
}

int zb_var_unset(struct zbash *sh, const char *name)
{
    struct zb_var **pp = &sh->vars;
    while (*pp != NULL) {
        struct zb_var *v = *pp;
        if (strcmp(v->name, name) == 0) {
            *pp = v->next;
            kfree(v->name);
            kfree(v->value);
            kfree(v);
            return 1;
        }
        pp = &v->next;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* positional parameters                                              */
/* ------------------------------------------------------------------ */

void zb_pos_free(struct zb_pos *p)
{
    for (int i = 0; i < p->count; i++) {
        kfree(p->items[i]);
    }
    if (p->items != NULL) {
        kfree(p->items);
    }
    p->items = NULL;
    p->count = 0;
}

int zb_pos_set(struct zbash *sh, int argc, char **argv)
{
    struct zb_pos np;
    np.items = NULL;
    np.count = 0;

    if (argc > 0) {
        np.items = (char **)kmalloc((size_t)argc * sizeof(char *));
        if (np.items == NULL) {
            return -1;
        }
        for (int i = 0; i < argc; i++) {
            np.items[i] = zb_strdup(argv[i] != NULL ? argv[i] : "");
            if (np.items[i] == NULL) {
                for (int j = 0; j < i; j++) {
                    kfree(np.items[j]);
                }
                kfree(np.items);
                return -1;
            }
            np.count++;
        }
    }
    zb_pos_free(&sh->pos);
    sh->pos = np;
    return 0;
}

void zb_pos_clear(struct zbash *sh)
{
    zb_pos_free(&sh->pos);
}

/* ------------------------------------------------------------------ */
/* functions                                                          */
/* ------------------------------------------------------------------ */

struct zb_func *zb_func_find(struct zbash *sh, const char *name)
{
    for (struct zb_func *f = sh->funcs; f != NULL; f = f->next) {
        if (strcmp(f->name, name) == 0) {
            return f;
        }
    }
    return NULL;
}

int zb_func_set(struct zbash *sh, const char *name, const char *body)
{
    char *copy = zb_strdup(body);
    if (copy == NULL) {
        return -1;
    }
    struct zb_func *f = zb_func_find(sh, name);
    if (f != NULL) {
        kfree(f->body);
        f->body = copy;
        return 0;
    }
    f = (struct zb_func *)kmalloc(sizeof(*f));
    if (f == NULL) {
        kfree(copy);
        return -1;
    }
    f->name = zb_strdup(name);
    if (f->name == NULL) {
        kfree(copy);
        kfree(f);
        return -1;
    }
    f->body = copy;
    f->next = sh->funcs;
    sh->funcs = f;
    return 0;
}

/* ------------------------------------------------------------------ */
/* RAM files                                                          */
/* ------------------------------------------------------------------ */

/* Resolve name against the shell's current directory into a canonical
 * absolute path (components '.', '..' and repeated slashes normalized).
 * Lexical only: the result need not exist yet, so it also serves writes. */
int zb_path_resolve(struct zbash *sh, const char *name, char *out, size_t cap)
{
    if (name == NULL || name[0] == '\0' || out == NULL || cap < 2) {
        return -1;
    }

    char norm[ZEROS_PATH_MAX];
    size_t nlen = 0;
    const char *p = name;

    if (name[0] == '/') {
        norm[0] = '/';
        nlen = 1;
    } else {
        const char *base = (sh != NULL && sh->cwd[0] == '/') ? sh->cwd : "/";
        size_t blen = strlen(base);
        if (blen == 0 || blen >= sizeof(norm) || base[0] != '/') {
            return -1;
        }
        memcpy(norm, base, blen);
        nlen = blen;
    }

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
        size_t clen = (size_t)(p - start);
        if (clen == 1 && start[0] == '.') {
            continue;
        }
        if (clen == 2 && start[0] == '.' && start[1] == '.') {
            if (nlen > 1) {
                while (nlen > 1 && norm[nlen - 1] != '/') {
                    nlen--;
                }
                if (nlen > 1) {
                    nlen--;
                }
                norm[nlen] = '\0';
            }
            continue;
        }
        if (nlen > 1) {
            if (nlen + 1 >= sizeof(norm)) {
                return -1;
            }
            norm[nlen++] = '/';
        }
        if (nlen + clen >= sizeof(norm)) {
            return -1;
        }
        memcpy(norm + nlen, start, clen);
        nlen += clen;
        norm[nlen] = '\0';
    }

    norm[nlen] = '\0';
    if (nlen == 0) {
        norm[0] = '/';
        norm[1] = '\0';
        nlen = 1;
    }
    if (nlen + 1 > cap) {
        return -1;
    }
    memcpy(out, norm, nlen + 1);
    return 0;
}

static struct zb_ramfile *file_find_abs(struct zbash *sh, const char *path)
{
    for (struct zb_ramfile *f = sh->files; f != NULL; f = f->next) {
        if (strcmp(f->name, path) == 0) {
            return f;
        }
    }
    return NULL;
}

static struct zb_ramdir *dir_find_abs(struct zbash *sh, const char *path)
{
    for (struct zb_ramdir *d = sh->dirs; d != NULL; d = d->next) {
        if (strcmp(d->name, path) == 0) {
            return d;
        }
    }
    return NULL;
}

/* Split a canonical absolute path into a parent directory and final
 * component. Returns -1 for "/" or malformed paths. */
static int path_split_parent(const char *path, char *parent, size_t cap,
                             const char **base)
{
    if (path == NULL || path[0] != '/' || path[1] == '\0') {
        return -1;
    }
    const char *last = NULL;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/') {
            last = p;
        }
    }
    if (last == NULL || last[1] == '\0') {
        return -1;
    }
    size_t plen = (size_t)(last - path);
    if (plen == 0) {
        if (cap < 2) {
            return -1;
        }
        parent[0] = '/';
        parent[1] = '\0';
    } else {
        if (plen + 1 > cap) {
            return -1;
        }
        memcpy(parent, path, plen);
        parent[plen] = '\0';
    }
    if (base != NULL) {
        *base = last + 1;
    }
    return 0;
}

static int path_is_direct_child(const char *path, const char *dir)
{
    if (strcmp(dir, "/") == 0) {
        return path[0] == '/' && path[1] != '\0' &&
               strchr(path + 1, '/') == NULL;
    }
    size_t dl = strlen(dir);
    if (strncmp(path, dir, dl) != 0 || path[dl] != '/') {
        return 0;
    }
    const char *rest = path + dl + 1;
    return rest[0] != '\0' && strchr(rest, '/') == NULL;
}

enum zb_path_kind zb_path_kind_abs(struct zbash *sh, const char *path)
{
    if (sh == NULL || path == NULL || path[0] != '/') {
        return ZB_PATH_NONE;
    }
    if (file_find_abs(sh, path) != NULL) {
        return ZB_PATH_RAM_FILE;
    }
    if (dir_find_abs(sh, path) != NULL) {
        return ZB_PATH_RAM_DIR;
    }
    struct vfs_node *node = NULL;
    if (vfs_lookup(vfs_root(), path, &node) != 0 || node == NULL) {
        return ZB_PATH_NONE;
    }
    if (node->type == ZDT_DIR) {
        return ZB_PATH_VFS_DIR;
    }
    if (node->type == ZDT_FILE) {
        return ZB_PATH_VFS_FILE;
    }
    return ZB_PATH_NONE;
}

int zb_is_dir_abs(struct zbash *sh, const char *path)
{
    enum zb_path_kind k = zb_path_kind_abs(sh, path);
    return k == ZB_PATH_RAM_DIR || k == ZB_PATH_VFS_DIR;
}

struct zb_ramfile *zb_file_find(struct zbash *sh, const char *name)
{
    char path[ZEROS_PATH_MAX];
    if (zb_path_resolve(sh, name, path, sizeof(path)) != 0) {
        return NULL;
    }
    return file_find_abs(sh, path);
}

void zb_file_clear(struct zb_ramfile *f)
{
    if (f->dev_null) {
        return;
    }
    if (f->vfs_node != NULL) {
        if (vfs_truncate_node(f->vfs_node) == 0) f->vfs_offset = 0;
        return;
    }
    f->len = 0;
    if (f->data != NULL) {
        f->data[0] = '\0';
    }
}

/* Read an input file into a freshly allocated NUL-terminated buffer. RAM
 * files shadow the read-only Zerofs/disk VFS. Returns 0 on success, -1 when
 * the path does not exist, -2 for a directory and -3 on allocation failure. */
int zb_input_read(struct zbash *sh, const char *name, char **out, size_t *len,
                  int *is_dir)
{
    if (is_dir != NULL) {
        *is_dir = 0;
    }
    *out = NULL;
    *len = 0;
    if (name == NULL || name[0] == '\0') {
        return -1;
    }

    char path[ZEROS_PATH_MAX];
    if (zb_path_resolve(sh, name, path, sizeof(path)) != 0) {
        return -1;
    }

    enum zb_path_kind kind = zb_path_kind_abs(sh, path);
    if (kind == ZB_PATH_NONE) {
        return -1;
    }
    if (kind == ZB_PATH_RAM_DIR || kind == ZB_PATH_VFS_DIR) {
        if (is_dir != NULL) {
            *is_dir = 1;
        }
        return -2;
    }

    const uint8_t *data;
    size_t n;
    if (kind == ZB_PATH_RAM_FILE) {
        struct zb_ramfile *f = file_find_abs(sh, path);
        if (f->vfs_node != NULL) {
            const size_t cap = ZB_DEVICE_READ_MAX;
            char *buf = (char *)kmalloc(cap + 1);
            if (buf == NULL) return -3;
            size_t used = 0;
            while (used < cap) {
                size_t chunk = cap - used;
                if (chunk > 128) chunk = 128;
                int64_t got = vfs_read_node(f->vfs_node, used, buf + used, chunk);
                if (got < 0) { kfree(buf); return -1; }
                if (got == 0) break;
                used += (size_t)got;
            }
            if (used == cap) {
                char probe;
                if (vfs_read_node(f->vfs_node, used, &probe, 1) > 0) {
                    kfree(buf);
                    return -3;
                }
            }
            buf[used] = '\0';
            *out = buf;
            *len = used;
            return 0;
        }
        data = (const uint8_t *)(f->data != NULL ? f->data : "");
        n = f->len;
    } else {
        struct vfs_node *node = NULL;
        if (vfs_lookup(vfs_root(), path, &node) != 0 || node == NULL ||
            node->type != ZDT_FILE) {
            return -1;
        }
        if (node->device != VFS_DEVICE_NONE) {
            /* Synthetic nodes such as /proc have no backing data or fixed
             * size. Read them through VFS so every terminal utility sees the
             * same generated contents as the read syscall. */
            const size_t cap = ZB_DEVICE_READ_MAX;
            char *buf = (char *)kmalloc(cap + 1);
            if (buf == NULL) return -3;
            size_t used = 0;
            while (used < cap) {
                size_t chunk = cap - used;
                if (chunk > 128) chunk = 128;
                int64_t got = vfs_read_node(node, used, buf + used, chunk);
                if (got < 0) { kfree(buf); return -1; }
                if (got == 0) break;
                used += (size_t)got;
            }
            if (used == cap) {
                char probe;
                if (vfs_read_node(node, used, &probe, 1) > 0) {
                    kfree(buf);
                    return -3;
                }
            }
            buf[used] = '\0';
            *out = buf;
            *len = used;
            return 0;
        }
        data = node->data != NULL ? node->data : (const uint8_t *)"";
        n = (size_t)node->size;
    }

    char *buf = (char *)kmalloc(n + 1);
    if (buf == NULL) {
        return -3;
    }
    if (n > 0) {
        memcpy(buf, data, n);
    }
    buf[n] = '\0';
    *out = buf;
    *len = n;
    return 0;
}

int zb_input_exists(struct zbash *sh, const char *name, int *is_dir)
{
    if (is_dir != NULL) {
        *is_dir = 0;
    }
    if (name == NULL || name[0] == '\0') {
        return 0;
    }
    char path[ZEROS_PATH_MAX];
    if (zb_path_resolve(sh, name, path, sizeof(path)) != 0) {
        return 0;
    }
    enum zb_path_kind kind = zb_path_kind_abs(sh, path);
    if (kind == ZB_PATH_NONE) {
        return 0;
    }
    if (is_dir != NULL) {
        *is_dir = (kind == ZB_PATH_RAM_DIR || kind == ZB_PATH_VFS_DIR);
    }
    return 1;
}

int zb_file_open(struct zbash *sh, const char *name, int truncate,
                 struct zb_ramfile **out)
{
    if (out != NULL) {
        *out = NULL;
    }
    char path[ZEROS_PATH_MAX];
    if (name == NULL || name[0] == '\0' ||
        zb_path_resolve(sh, name, path, sizeof(path)) != 0) {
        return ZB_FS_ERR_INVAL;
    }
    /* Writes to /dev/null are discarded instead of creating a RAM file. */
    static struct zb_ramfile devnull = {
        "/dev/null", NULL, 0, 0, NULL, 1, NULL, 0,
    };
    if (strcmp(path, "/dev/null") == 0) {
        if (out != NULL) {
            *out = &devnull;
        }
        return ZB_FS_OK;
    }
    enum zb_path_kind kind = zb_path_kind_abs(sh, path);
    if (kind == ZB_PATH_RAM_FILE) {
        struct zb_ramfile *f = file_find_abs(sh, path);
        if (truncate) {
            zb_file_clear(f);
        } else if (f->vfs_node != NULL) {
            f->vfs_offset = f->vfs_node->device == VFS_DEVICE_RAMDISK
                                ? 0 : f->vfs_node->size;
        }
        if (out != NULL) {
            *out = f;
        }
        return ZB_FS_OK;
    }
    if (kind == ZB_PATH_RAM_DIR || kind == ZB_PATH_VFS_DIR) {
        return ZB_FS_ERR_ISDIR;
    }

    /* Writable VFS nodes are shared with userspace file descriptors. Keep a
     * shell-side cursor only; all bytes and truncation go through VFS. */
    struct vfs_node *vnode = NULL;
    if (vfs_lookup(vfs_root(), path, &vnode) == 0 && vnode != NULL) {
        if (vnode->type != ZDT_FILE) return ZB_FS_ERR_ISDIR;
        if (vnode->writable || vnode->device == VFS_DEVICE_NULL) {
            struct zb_ramfile *f = (struct zb_ramfile *)kzalloc(sizeof(*f));
            if (f == NULL) return ZB_FS_ERR_NOMEM;
            f->name = zb_strdup(path);
            if (f->name == NULL) { kfree(f); return ZB_FS_ERR_NOMEM; }
            f->vfs_node = vnode;
            f->dev_null = vnode->device == VFS_DEVICE_NULL;
            if (truncate && !f->dev_null && vfs_truncate_node(vnode) != 0) {
                kfree(f->name); kfree(f); return ZB_FS_ERR_ROFS;
            }
            f->vfs_offset = vnode->device == VFS_DEVICE_RAMDISK ? 0 : vnode->size;
            f->next = sh->files;
            sh->files = f;
            if (out != NULL) *out = f;
            return ZB_FS_OK;
        }
        return ZB_FS_ERR_ROFS;
    }

    /* A new RAM file needs an existing parent directory. Existing VFS files
     * may be shadowed by a RAM file, but VFS directories never are. */
    char parent[ZEROS_PATH_MAX];
    if (path_split_parent(path, parent, sizeof(parent), NULL) != 0) {
        return ZB_FS_ERR_INVAL;
    }
    enum zb_path_kind pk = zb_path_kind_abs(sh, parent);
    if (pk == ZB_PATH_NONE) {
        return ZB_FS_ERR_NOTFOUND;
    }
    if (pk != ZB_PATH_RAM_DIR && pk != ZB_PATH_VFS_DIR) {
        return ZB_FS_ERR_NOTDIR;
    }

    struct vfs_node *parent_node = NULL;
    if (vfs_lookup(vfs_root(), parent, &parent_node) == 0 &&
        parent_node != NULL && parent_node->writable) {
        const char *base = NULL;
        char ignored[ZEROS_PATH_MAX];
        if (path_split_parent(path, ignored, sizeof(ignored), &base) != 0)
            return ZB_FS_ERR_INVAL;
        struct vfs_node *node = vfs_create_file(parent_node, base);
        if (node == NULL) return ZB_FS_ERR_NOMEM;
        struct zb_ramfile *f = (struct zb_ramfile *)kzalloc(sizeof(*f));
        if (f == NULL) return ZB_FS_ERR_NOMEM;
        f->name = zb_strdup(path);
        if (f->name == NULL) { kfree(f); return ZB_FS_ERR_NOMEM; }
        f->vfs_node = node;
        f->vfs_offset = 0;
        f->next = sh->files;
        sh->files = f;
        if (out != NULL) *out = f;
        return ZB_FS_OK;
    }

    struct zb_ramfile *f = (struct zb_ramfile *)kmalloc(sizeof(*f));
    if (f == NULL) {
        return ZB_FS_ERR_NOMEM;
    }
    f->name = zb_strdup(path);
    if (f->name == NULL) {
        kfree(f);
        return ZB_FS_ERR_NOMEM;
    }
    f->data = NULL;
    f->len = 0;
    f->cap = 0;
    f->dev_null = 0;
    f->vfs_node = NULL;
    f->vfs_offset = 0;
    f->next = sh->files;
    sh->files = f;
    if (out != NULL) {
        *out = f;
    }
    return ZB_FS_OK;
}

/* ------------------------------------------------------------------ */
/* RAM directory operations (mkdir / rmdir / rm / touch)              */
/* ------------------------------------------------------------------ */

static int ramdir_add_abs(struct zbash *sh, const char *path)
{
    struct zb_ramdir *d = (struct zb_ramdir *)kmalloc(sizeof(*d));
    if (d == NULL) {
        return -1;
    }
    d->name = zb_strdup(path);
    if (d->name == NULL) {
        kfree(d);
        return -1;
    }
    d->next = sh->dirs;
    sh->dirs = d;
    return 0;
}

static void ramfile_unlink(struct zbash *sh, struct zb_ramfile *victim)
{
    struct zb_ramfile **pp = &sh->files;
    while (*pp != NULL) {
        if (*pp == victim) {
            *pp = victim->next;
            kfree(victim->name);
            if (victim->data != NULL) {
                kfree(victim->data);
            }
            kfree(victim);
            return;
        }
        pp = &(*pp)->next;
    }
}

static void ramdir_unlink(struct zbash *sh, struct zb_ramdir *victim)
{
    struct zb_ramdir **pp = &sh->dirs;
    while (*pp != NULL) {
        if (*pp == victim) {
            *pp = victim->next;
            kfree(victim->name);
            kfree(victim);
            return;
        }
        pp = &(*pp)->next;
    }
}

static int ramdir_is_empty(struct zbash *sh, const char *path)
{
    for (struct zb_ramfile *f = sh->files; f != NULL; f = f->next) {
        if (path_is_direct_child(f->name, path)) {
            return 0;
        }
    }
    for (struct zb_ramdir *d = sh->dirs; d != NULL; d = d->next) {
        if (path_is_direct_child(d->name, path)) {
            return 0;
        }
    }
    return 1;
}

static void ram_remove_tree(struct zbash *sh, const char *dirpath)
{
    for (;;) {
        struct zb_ramfile *victim = NULL;
        for (struct zb_ramfile *f = sh->files; f != NULL; f = f->next) {
            if (path_is_direct_child(f->name, dirpath)) {
                victim = f;
                break;
            }
        }
        if (victim == NULL) {
            break;
        }
        ramfile_unlink(sh, victim);
    }
    for (;;) {
        char child[ZEROS_PATH_MAX];
        int found = 0;
        for (struct zb_ramdir *d = sh->dirs; d != NULL; d = d->next) {
            if (path_is_direct_child(d->name, dirpath)) {
                size_t len = strlen(d->name);
                if (len >= sizeof(child)) {
                    break;
                }
                memcpy(child, d->name, len + 1);
                found = 1;
                break;
            }
        }
        if (!found) {
            break;
        }
        ram_remove_tree(sh, child);
    }
    struct zb_ramdir *self = dir_find_abs(sh, dirpath);
    if (self != NULL) {
        ramdir_unlink(sh, self);
    }
}

static int create_missing_parents(struct zbash *sh, const char *path)
{
    char prefix[ZEROS_PATH_MAX];
    size_t plen = 0;
    prefix[0] = '\0';
    const char *p = path;
    while (*p == '/') {
        p++;
    }
    while (*p != '\0') {
        const char *start = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        size_t clen = (size_t)(p - start);
        if (plen + 1 + clen + 1 > sizeof(prefix)) {
            return ZB_FS_ERR_INVAL;
        }
        prefix[plen++] = '/';
        memcpy(prefix + plen, start, clen);
        plen += clen;
        prefix[plen] = '\0';

        enum zb_path_kind kind = zb_path_kind_abs(sh, prefix);
        if (kind == ZB_PATH_RAM_FILE || kind == ZB_PATH_VFS_FILE) {
            return ZB_FS_ERR_NOTDIR;
        }
        if (kind == ZB_PATH_NONE) {
            if (ramdir_add_abs(sh, prefix) != 0) {
                return ZB_FS_ERR_NOMEM;
            }
        }
        while (*p == '/') {
            p++;
        }
    }
    return ZB_FS_OK;
}

int zb_mkdir(struct zbash *sh, const char *name, int parents)
{
    char path[ZEROS_PATH_MAX];
    if (name == NULL || name[0] == '\0' ||
        zb_path_resolve(sh, name, path, sizeof(path)) != 0) {
        return ZB_FS_ERR_INVAL;
    }
    if (parents) {
        return create_missing_parents(sh, path);
    }
    enum zb_path_kind kind = zb_path_kind_abs(sh, path);
    if (kind != ZB_PATH_NONE) {
        return ZB_FS_ERR_EXISTS;
    }
    char parent[ZEROS_PATH_MAX];
    if (path_split_parent(path, parent, sizeof(parent), NULL) != 0) {
        return ZB_FS_ERR_INVAL;
    }
    enum zb_path_kind pk = zb_path_kind_abs(sh, parent);
    if (pk == ZB_PATH_NONE) {
        return ZB_FS_ERR_NOTFOUND;
    }
    if (pk != ZB_PATH_RAM_DIR && pk != ZB_PATH_VFS_DIR) {
        return ZB_FS_ERR_NOTDIR;
    }
    if (ramdir_add_abs(sh, path) != 0) {
        return ZB_FS_ERR_NOMEM;
    }
    return ZB_FS_OK;
}

int zb_rmdir(struct zbash *sh, const char *name)
{
    char path[ZEROS_PATH_MAX];
    if (name == NULL || name[0] == '\0' ||
        zb_path_resolve(sh, name, path, sizeof(path)) != 0) {
        return ZB_FS_ERR_INVAL;
    }
    enum zb_path_kind kind = zb_path_kind_abs(sh, path);
    if (kind == ZB_PATH_NONE) {
        return ZB_FS_ERR_NOTFOUND;
    }
    if (kind == ZB_PATH_RAM_FILE || kind == ZB_PATH_VFS_FILE) {
        return ZB_FS_ERR_NOTDIR;
    }
    if (kind == ZB_PATH_VFS_DIR) {
        return ZB_FS_ERR_ROFS;
    }
    if (!ramdir_is_empty(sh, path)) {
        return ZB_FS_ERR_NOTEMPTY;
    }
    struct zb_ramdir *d = dir_find_abs(sh, path);
    if (d != NULL) {
        ramdir_unlink(sh, d);
    }
    return ZB_FS_OK;
}

int zb_rm(struct zbash *sh, const char *name, int recursive)
{
    char path[ZEROS_PATH_MAX];
    if (name == NULL || name[0] == '\0' ||
        zb_path_resolve(sh, name, path, sizeof(path)) != 0) {
        return ZB_FS_ERR_INVAL;
    }
    enum zb_path_kind kind = zb_path_kind_abs(sh, path);
    if (kind == ZB_PATH_NONE) {
        return ZB_FS_ERR_NOTFOUND;
    }
    if (kind == ZB_PATH_RAM_FILE) {
        struct zb_ramfile *f = file_find_abs(sh, path);
        if (f != NULL) {
            ramfile_unlink(sh, f);
        }
        return ZB_FS_OK;
    }
    if (kind == ZB_PATH_RAM_DIR) {
        if (!recursive) {
            return ZB_FS_ERR_ISDIR;
        }
        ram_remove_tree(sh, path);
        return ZB_FS_OK;
    }
    if (kind == ZB_PATH_VFS_FILE) {
        return ZB_FS_ERR_ROFS;
    }
    /* VFS directory: never delete; without -r report it as a directory. */
    return recursive ? ZB_FS_ERR_ROFS : ZB_FS_ERR_ISDIR;
}

int zb_touch(struct zbash *sh, const char *name)
{
    char path[ZEROS_PATH_MAX];
    if (name == NULL || name[0] == '\0' ||
        zb_path_resolve(sh, name, path, sizeof(path)) != 0) {
        return ZB_FS_ERR_INVAL;
    }
    enum zb_path_kind kind = zb_path_kind_abs(sh, path);
    if (kind == ZB_PATH_RAM_FILE) {
        return ZB_FS_OK;
    }
    if (kind == ZB_PATH_RAM_DIR || kind == ZB_PATH_VFS_DIR) {
        return ZB_FS_ERR_ISDIR;
    }
    if (kind == ZB_PATH_VFS_FILE) {
        return ZB_FS_ERR_ROFS;
    }
    char parent[ZEROS_PATH_MAX];
    if (path_split_parent(path, parent, sizeof(parent), NULL) != 0) {
        return ZB_FS_ERR_INVAL;
    }
    enum zb_path_kind pk = zb_path_kind_abs(sh, parent);
    if (pk == ZB_PATH_NONE) {
        return ZB_FS_ERR_NOTFOUND;
    }
    if (pk != ZB_PATH_RAM_DIR && pk != ZB_PATH_VFS_DIR) {
        return ZB_FS_ERR_NOTDIR;
    }
    struct zb_ramfile *f = NULL;
    int rc = zb_file_open(sh, name, 0, &f);
    if (rc != ZB_FS_OK || f == NULL) {
        return rc != ZB_FS_OK ? rc : ZB_FS_ERR_NOMEM;
    }
    return ZB_FS_OK;
}

static const char *path_base_name(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/') {
            base = p + 1;
        }
    }
    return base;
}

static int path_join_dir(const char *dir, const char *base, char *out,
                         size_t cap)
{
    size_t dl = strlen(dir);
    size_t bl = strlen(base);
    if (dl == 0 || bl == 0) {
        return -1;
    }
    if (strcmp(dir, "/") == 0) {
        if (1 + bl + 1 > cap) {
            return -1;
        }
        out[0] = '/';
        memcpy(out + 1, base, bl + 1);
        return 0;
    }
    if (dl + 1 + bl + 1 > cap) {
        return -1;
    }
    memcpy(out, dir, dl);
    out[dl] = '/';
    memcpy(out + dl + 1, base, bl + 1);
    return 0;
}

/* True when path is dir itself or lives beneath it. */
static int path_is_within(const char *path, const char *dir)
{
    if (strcmp(path, dir) == 0) {
        return 1;
    }
    if (strcmp(dir, "/") == 0) {
        return path[0] == '/' && path[1] != '\0';
    }
    size_t n = strlen(dir);
    return strncmp(path, dir, n) == 0 && path[n] == '/';
}

static int name_list_add_unique(struct zb_fields *out, const char *name)
{
    for (int i = 0; i < out->n; i++) {
        if (strcmp(out->v[i], name) == 0) {
            return 0;
        }
    }
    char *copy = zb_strdup(name);
    if (copy == NULL) {
        return -1;
    }
    if (zb_fields_push(out, copy) != 0) {
        kfree(copy);
        return -1;
    }
    return 0;
}

static void names_sort(struct zb_fields *out)
{
    for (int i = 1; i < out->n; i++) {
        char *key = out->v[i];
        int j = i - 1;
        while (j >= 0 && strcmp(out->v[j], key) > 0) {
            out->v[j + 1] = out->v[j];
            j--;
        }
        out->v[j + 1] = key;
    }
}

int zb_dir_list(struct zbash *sh, const char *abs_dir, struct zb_fields *out)
{
    if (sh == NULL || abs_dir == NULL || abs_dir[0] != '/' ||
        !zb_is_dir_abs(sh, abs_dir)) {
        return -1;
    }
    struct vfs_node *dir = NULL;
    if (vfs_lookup(vfs_root(), abs_dir, &dir) != 0 || dir == NULL ||
        dir->type != ZDT_DIR) {
        dir = NULL;
    }
    if (dir != NULL) {
        for (struct vfs_node *c = dir->children; c != NULL; c = c->next) {
            if (name_list_add_unique(out, c->name) != 0) {
                return -1;
            }
        }
    }
    for (struct zb_ramfile *f = sh->files; f != NULL; f = f->next) {
        if (path_is_direct_child(f->name, abs_dir) &&
            name_list_add_unique(out, path_base_name(f->name)) != 0) {
            return -1;
        }
    }
    for (struct zb_ramdir *d = sh->dirs; d != NULL; d = d->next) {
        if (path_is_direct_child(d->name, abs_dir) &&
            name_list_add_unique(out, path_base_name(d->name)) != 0) {
            return -1;
        }
    }
    names_sort(out);
    return 0;
}

static int cp_dir_recursive(struct zbash *sh, const char *spath,
                            const char *target);

int zb_cp(struct zbash *sh, const char *src, const char *dst, int recursive)
{
    if (src == NULL || dst == NULL || src[0] == '\0' || dst[0] == '\0') {
        return ZB_FS_ERR_INVAL;
    }
    char spath[ZEROS_PATH_MAX];
    char dpath[ZEROS_PATH_MAX];
    if (zb_path_resolve(sh, src, spath, sizeof(spath)) != 0 ||
        zb_path_resolve(sh, dst, dpath, sizeof(dpath)) != 0) {
        return ZB_FS_ERR_INVAL;
    }
    enum zb_path_kind skind = zb_path_kind_abs(sh, spath);
    if (skind == ZB_PATH_NONE) {
        return ZB_FS_ERR_NOTFOUND;
    }
    int sdir = (skind == ZB_PATH_RAM_DIR || skind == ZB_PATH_VFS_DIR);
    if (sdir && !recursive) {
        return ZB_FS_ERR_NEED_R;
    }
    if (strcmp(spath, "/") == 0) {
        /* Copying the root over itself or into its own tree is not useful. */
        return ZB_FS_ERR_SAME;
    }

    char target[ZEROS_PATH_MAX];
    enum zb_path_kind dkind = zb_path_kind_abs(sh, dpath);
    if (dkind == ZB_PATH_RAM_DIR || dkind == ZB_PATH_VFS_DIR) {
        if (path_join_dir(dpath, path_base_name(spath), target,
                          sizeof(target)) != 0) {
            return ZB_FS_ERR_INVAL;
        }
    } else {
        memcpy(target, dpath, strlen(dpath) + 1);
    }
    if (strcmp(spath, target) == 0) {
        return ZB_FS_ERR_SAME;
    }

    enum zb_path_kind tkind = zb_path_kind_abs(sh, target);
    if (!sdir) {
        if (tkind == ZB_PATH_RAM_DIR || tkind == ZB_PATH_VFS_DIR) {
            return ZB_FS_ERR_ISDIR;
        }
        char *data = NULL;
        size_t len = 0;
        int is_dir = 0;
        int rrc = zb_input_read(sh, spath, &data, &len, &is_dir);
        if (rrc != 0) {
            if (rrc == -2) {
                return ZB_FS_ERR_ISDIR;
            }
            return ZB_FS_ERR_NOTFOUND;
        }
        struct zb_ramfile *out = NULL;
        int rc = zb_file_open(sh, target, 1, &out);
        if (rc != ZB_FS_OK) {
            kfree(data);
            return rc;
        }
        if (zb_file_append(out, data, len) != 0) {
            kfree(data);
            return ZB_FS_ERR_NOMEM;
        }
        kfree(data);
        return ZB_FS_OK;
    }

    if (tkind == ZB_PATH_RAM_FILE || tkind == ZB_PATH_VFS_FILE) {
        return ZB_FS_ERR_NOTDIR;
    }
    if (path_is_within(target, spath)) {
        return ZB_FS_ERR_INVAL;
    }
    if (tkind == ZB_PATH_NONE) {
        int mk = zb_mkdir(sh, target, 0);
        if (mk != ZB_FS_OK) {
            return mk;
        }
    }
    return cp_dir_recursive(sh, spath, target);
}

static int cp_dir_recursive(struct zbash *sh, const char *spath,
                            const char *target)
{
    struct vfs_node *snode = NULL;
    int svfs = vfs_lookup(vfs_root(), spath, &snode) == 0 && snode != NULL &&
               snode->type == ZDT_DIR;
    if (svfs) {
        for (struct vfs_node *c = snode->children; c != NULL; c = c->next) {
            char child[ZEROS_PATH_MAX];
            if (path_join_dir(spath, c->name, child, sizeof(child)) != 0) {
                return ZB_FS_ERR_INVAL;
            }
            int rc = zb_cp(sh, child, target, 1);
            if (rc != ZB_FS_OK) {
                return rc;
            }
        }
    }
    for (struct zb_ramfile *f = sh->files; f != NULL; f = f->next) {
        if (!path_is_direct_child(f->name, spath)) {
            continue;
        }
        char child[ZEROS_PATH_MAX];
        size_t n = strlen(f->name);
        if (n + 1 > sizeof(child)) {
            return ZB_FS_ERR_INVAL;
        }
        memcpy(child, f->name, n + 1);
        int rc = zb_cp(sh, child, target, 1);
        if (rc != ZB_FS_OK) {
            return rc;
        }
    }
    for (struct zb_ramdir *d = sh->dirs; d != NULL; d = d->next) {
        if (!path_is_direct_child(d->name, spath)) {
            continue;
        }
        char child[ZEROS_PATH_MAX];
        size_t n = strlen(d->name);
        if (n + 1 > sizeof(child)) {
            return ZB_FS_ERR_INVAL;
        }
        memcpy(child, d->name, n + 1);
        int rc = zb_cp(sh, child, target, 1);
        if (rc != ZB_FS_OK) {
            return rc;
        }
    }
    return ZB_FS_OK;
}

struct rename_link {
    char **slot;
    char *newname;
    struct rename_link *next;
};

static int path_reprefix(const char *oldp, const char *newp,
                         const char *name, char *out, size_t cap)
{
    size_t ol = strlen(oldp);
    size_t nl = strlen(newp);
    if (strcmp(name, oldp) == 0) {
        if (nl + 1 > cap) {
            return -1;
        }
        memcpy(out, newp, nl + 1);
        return 0;
    }
    if (strncmp(name, oldp, ol) == 0 && name[ol] == '/') {
        size_t rest = strlen(name + ol);
        if (nl + rest + 1 > cap) {
            return -1;
        }
        memcpy(out, newp, nl);
        memcpy(out + nl, name + ol, rest + 1);
        return 0;
    }
    return 1;
}

static int rename_add(char **slot, const char *oldp, const char *newp,
                      struct rename_link **head)
{
    char buf[ZEROS_PATH_MAX];
    int rc = path_reprefix(oldp, newp, *slot, buf, sizeof(buf));
    if (rc == 1) {
        return 0;
    }
    if (rc != 0) {
        return -1;
    }
    struct rename_link *n = (struct rename_link *)kmalloc(sizeof(*n));
    if (n == NULL) {
        return -2;
    }
    n->newname = zb_strdup(buf);
    if (n->newname == NULL) {
        kfree(n);
        return -2;
    }
    n->slot = slot;
    n->next = *head;
    *head = n;
    return 0;
}

static void rename_links_free(struct rename_link *n)
{
    while (n != NULL) {
        struct rename_link *next = n->next;
        kfree(n->newname);
        kfree(n);
        n = next;
    }
}

static int ram_rename_prefix(struct zbash *sh, const char *oldp,
                             const char *newp)
{
    struct rename_link *links = NULL;
    int err = ZB_FS_OK;
    for (struct zb_ramdir *d = sh->dirs; d != NULL; d = d->next) {
        int rc = rename_add(&d->name, oldp, newp, &links);
        if (rc != 0) {
            err = rc == -1 ? ZB_FS_ERR_INVAL : ZB_FS_ERR_NOMEM;
            break;
        }
    }
    for (struct zb_ramfile *f = sh->files; f != NULL && err == ZB_FS_OK;
         f = f->next) {
        int rc = rename_add(&f->name, oldp, newp, &links);
        if (rc != 0) {
            err = rc == -1 ? ZB_FS_ERR_INVAL : ZB_FS_ERR_NOMEM;
            break;
        }
    }
    if (err != ZB_FS_OK) {
        rename_links_free(links);
        return err;
    }
    while (links != NULL) {
        struct rename_link *n = links;
        links = n->next;
        kfree(*n->slot);
        *n->slot = n->newname;
        kfree(n);
    }
    return ZB_FS_OK;
}

int zb_mv(struct zbash *sh, const char *src, const char *dst)
{
    if (src == NULL || dst == NULL || src[0] == '\0' || dst[0] == '\0') {
        return ZB_FS_ERR_INVAL;
    }
    char spath[ZEROS_PATH_MAX];
    char dpath[ZEROS_PATH_MAX];
    if (zb_path_resolve(sh, src, spath, sizeof(spath)) != 0 ||
        zb_path_resolve(sh, dst, dpath, sizeof(dpath)) != 0) {
        return ZB_FS_ERR_INVAL;
    }
    enum zb_path_kind skind = zb_path_kind_abs(sh, spath);
    if (skind == ZB_PATH_NONE) {
        return ZB_FS_ERR_NOTFOUND;
    }
    if (skind == ZB_PATH_VFS_FILE || skind == ZB_PATH_VFS_DIR) {
        return ZB_FS_ERR_ROFS;
    }
    if (strcmp(spath, "/") == 0) {
        return ZB_FS_ERR_INVAL;
    }

    char target[ZEROS_PATH_MAX];
    enum zb_path_kind dkind = zb_path_kind_abs(sh, dpath);
    if (dkind == ZB_PATH_RAM_DIR || dkind == ZB_PATH_VFS_DIR) {
        if (path_join_dir(dpath, path_base_name(spath), target,
                          sizeof(target)) != 0) {
            return ZB_FS_ERR_INVAL;
        }
    } else {
        memcpy(target, dpath, strlen(dpath) + 1);
    }
    if (strcmp(spath, target) == 0) {
        return ZB_FS_ERR_SAME;
    }

    char parent[ZEROS_PATH_MAX];
    if (path_split_parent(target, parent, sizeof(parent), NULL) != 0) {
        return ZB_FS_ERR_INVAL;
    }
    enum zb_path_kind pk = zb_path_kind_abs(sh, parent);
    if (pk == ZB_PATH_NONE) {
        return ZB_FS_ERR_NOTFOUND;
    }
    if (pk != ZB_PATH_RAM_DIR && pk != ZB_PATH_VFS_DIR) {
        return ZB_FS_ERR_NOTDIR;
    }

    /* Renaming onto the device node would shadow /dev/null with a RAM
     * file; keep the device permanent instead. */
    if (strcmp(target, "/dev/null") == 0) {
        return ZB_FS_ERR_ROFS;
    }
    enum zb_path_kind tkind = zb_path_kind_abs(sh, target);
    if (skind == ZB_PATH_RAM_FILE) {
        if (tkind == ZB_PATH_RAM_DIR || tkind == ZB_PATH_VFS_DIR) {
            return ZB_FS_ERR_ISDIR;
        }
        if (tkind == ZB_PATH_RAM_FILE) {
            struct zb_ramfile *victim = file_find_abs(sh, target);
            if (victim != NULL) {
                ramfile_unlink(sh, victim);
            }
        }
        struct zb_ramfile *f = file_find_abs(sh, spath);
        if (f == NULL) {
            return ZB_FS_ERR_NOTFOUND;
        }
        char *newname = zb_strdup(target);
        if (newname == NULL) {
            return ZB_FS_ERR_NOMEM;
        }
        kfree(f->name);
        f->name = newname;
        return ZB_FS_OK;
    }

    /* RAM directory. */
    if (path_is_within(target, spath)) {
        return ZB_FS_ERR_INVAL;
    }
    if (tkind != ZB_PATH_NONE) {
        return ZB_FS_ERR_EXISTS;
    }
    return ram_rename_prefix(sh, spath, target);
}

int zb_file_putc(struct zb_ramfile *f, char c)
{
    if (f->dev_null) {
        return 0;
    }
    if (f->vfs_node != NULL) {
        int64_t written = vfs_write_node(f->vfs_node, f->vfs_offset, &c, 1);
        if (written != 1) return -1;
        f->vfs_offset++;
        return 0;
    }
    if (f->len + 2 > f->cap) {
        size_t ncap = f->cap > 0 ? f->cap * 2 : 64;
        while (ncap < f->len + 2) {
            ncap *= 2;
        }
        char *nd = (char *)kmalloc(ncap);
        if (nd == NULL) {
            return -1;
        }
        if (f->data != NULL) {
            if (f->len > 0) {
                memcpy(nd, f->data, f->len);
            }
            kfree(f->data);
        }
        f->data = nd;
        f->cap = ncap;
    }
    f->data[f->len++] = c;
    f->data[f->len] = '\0';
    return 0;
}

int zb_file_append(struct zb_ramfile *f, const char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (zb_file_putc(f, data[i]) != 0) {
            return -1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* local variable frames                                              */
/* ------------------------------------------------------------------ */

void zb_frame_restore(struct zbash *sh, struct zb_frame *frame)
{
    struct zb_local *l = frame->locals;
    while (l != NULL) {
        struct zb_local *next = l->next;
        if (l->had_old) {
            zb_var_set(sh, l->name, l->old_value);
        } else {
            zb_var_unset(sh, l->name);
        }
        kfree(l->name);
        if (l->old_value != NULL) {
            kfree(l->old_value);
        }
        kfree(l);
        l = next;
    }
    frame->locals = NULL;
}

void zb_frame_push(struct zbash *sh)
{
    struct zb_frame *f = (struct zb_frame *)kmalloc(sizeof(*f));
    if (f == NULL) {
        return;
    }
    f->locals = NULL;
    f->prev = sh->frame;
    sh->frame = f;
}

void zb_frame_pop(struct zbash *sh)
{
    if (sh->frame == NULL) {
        return;
    }
    struct zb_frame *f = sh->frame;
    sh->frame = f->prev;
    zb_frame_restore(sh, f);
    kfree(f);
}

int zb_local_set(struct zbash *sh, const char *name, const char *value)
{
    if (sh->frame == NULL) {
        return -1;
    }

    struct zb_local *l = sh->frame->locals;
    while (l != NULL && strcmp(l->name, name) != 0) {
        l = l->next;
    }
    if (l == NULL) {
        l = (struct zb_local *)kmalloc(sizeof(*l));
        if (l == NULL) {
            return -1;
        }
        l->name = zb_strdup(name);
        if (l->name == NULL) {
            kfree(l);
            return -1;
        }
        const char *old = zb_var_get(sh, name);
        l->had_old = (old != NULL);
        l->old_value = old != NULL ? zb_strdup(old) : NULL;
        if (old != NULL && l->old_value == NULL) {
            kfree(l->name);
            kfree(l);
            return -1;
        }
        l->next = sh->frame->locals;
        sh->frame->locals = l;
    }
    return zb_var_set(sh, name, value);
}

/* ------------------------------------------------------------------ */
/* flow helpers                                                       */
/* ------------------------------------------------------------------ */

void zb_clear_flow(struct zbash *sh)
{
    sh->flow = ZB_FLOW_NONE;
    sh->flow_level = 0;
    sh->flow_status = 0;
}

const char *zb_flow_name(int flow)
{
    switch (flow) {
    case ZB_FLOW_BREAK: return "break";
    case ZB_FLOW_CONTINUE: return "continue";
    case ZB_FLOW_RETURN: return "return";
    case ZB_FLOW_EXIT: return "exit";
    default: return "none";
    }
}
