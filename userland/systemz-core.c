#include "systemz-core.h"

void sz_buf_init(struct sz_buf *b, char *data, unsigned long cap)
{
    b->data = data;
    b->cap = cap;
    b->len = 0;
    if (cap != 0) {
        data[0] = '\0';
    }
}

void sz_buf_putc(struct sz_buf *b, char c)
{
    if (b->len + 1 < b->cap) {
        b->data[b->len++] = c;
        b->data[b->len] = '\0';
    }
}

void sz_buf_puts(struct sz_buf *b, const char *s)
{
    if (s == 0) {
        s = "(null)";
    }
    while (*s != '\0') {
        sz_buf_putc(b, *s++);
    }
}

void sz_buf_put_ulong(struct sz_buf *b, unsigned long v)
{
    char tmp[24];
    int n = 0;
    if (v == 0) {
        sz_buf_putc(b, '0');
        return;
    }
    while (v > 0 && n < (int)sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n > 0) {
        sz_buf_putc(b, tmp[--n]);
    }
}

void sz_buf_put_long(struct sz_buf *b, long v)
{
    if (v < 0) {
        sz_buf_putc(b, '-');
        unsigned long u = (unsigned long)(-(v + 1)) + 1UL;
        sz_buf_put_ulong(b, u);
    } else {
        sz_buf_put_ulong(b, (unsigned long)v);
    }
}

void sz_buf_put_hex(struct sz_buf *b, unsigned long v)
{
    static const char digits[] = "0123456789abcdef";
    sz_buf_puts(b, "0x");
    for (int i = 15; i >= 0; i--) {
        sz_buf_putc(b, digits[(v >> (i * 4)) & 0xF]);
    }
}

unsigned long sz_strlen(const char *s)
{
    unsigned long n = 0;
    if (s == 0) {
        return 0;
    }
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

int sz_strcmp(const char *a, const char *b)
{
    if (a == 0) a = "";
    if (b == 0) b = "";
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int sz_strncmp(const char *a, const char *b, unsigned long n)
{
    for (unsigned long i = 0; i < n; i++) {
        if (a[i] != b[i] || a[i] == '\0') {
            return (int)(unsigned char)a[i] - (int)(unsigned char)b[i];
        }
    }
    return 0;
}

void sz_strcpy(char *dst, const char *src, unsigned long cap)
{
    if (dst == 0 || cap == 0) {
        return;
    }
    unsigned long i = 0;
    if (src != 0) {
        while (src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

int sz_starts_with(const char *s, const char *prefix)
{
    unsigned long n = sz_strlen(prefix);
    return sz_strncmp(s, prefix, n) == 0;
}

int sz_ends_with(const char *s, const char *suffix)
{
    unsigned long sl = sz_strlen(s);
    unsigned long fl = sz_strlen(suffix);
    if (fl > sl) {
        return 0;
    }
    return sz_strcmp(s + sl - fl, suffix) == 0;
}

const char *sz_skip_ws(const char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
        s++;
    }
    return s;
}

unsigned long sz_trim_len(const char *s)
{
    unsigned long len = sz_strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        len--;
    }
    return len;
}

int sz_parse_uint(const char *s, unsigned long max, unsigned long *out)
{
    if (s == 0 || *s == '\0') {
        return -1;
    }
    unsigned long value = 0;
    while (*s != '\0') {
        if (*s < '0' || *s > '9') {
            return -1;
        }
        unsigned long digit = (unsigned long)(*s - '0');
        if (value > (max - digit) / 10) {
            return -1;
        }
        value = value * 10 + digit;
        s++;
    }
    *out = value;
    return 0;
}

int sz_valid_service_name(const char *name)
{
    if (name == 0) {
        return 0;
    }
    unsigned long len = sz_strlen(name);
    if (len == 0 || len >= SZ_NAME_LEN) {
        return 0;
    }
    for (unsigned long i = 0; i < len; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_')) {
            return 0;
        }
    }
    return 1;
}

void sz_normalize_service_name(const char *in, char *out, unsigned long cap)
{
    sz_strcpy(out, in, cap);
    unsigned long len = sz_strlen(out);
    if (len > 8 && sz_ends_with(out, ".service")) {
        out[len - 8] = '\0';
    }
}

int sz_make_request(char *out, unsigned long cap,
                    const struct sz_request *req)
{
    struct sz_buf b;
    sz_buf_init(&b, out, cap);
    sz_buf_puts(&b, "SZ1\n");
    sz_buf_puts(&b, "token ");
    sz_buf_puts(&b, req->token);
    sz_buf_puts(&b, "\ncmd ");
    sz_buf_puts(&b, req->cmd);
    sz_buf_puts(&b, "\narg ");
    sz_buf_puts(&b, req->arg);
    sz_buf_puts(&b, "\n");
    return b.len < cap ? 0 : -1;
}

int sz_parse_request(const char *text, struct sz_request *req)
{
    memset(req, 0, sizeof(*req));
    if (text == 0 || !sz_starts_with(text, "SZ1\n")) {
        return -1;
    }
    const char *p = text + 4;
    int have_token = 0;
    int have_cmd = 0;
    while (*p != '\0') {
        const char *line = p;
        while (*p != '\0' && *p != '\n') {
            p++;
        }
        unsigned long len = (unsigned long)(p - line);
        if (len > 0 && line[len - 1] == '\r') {
            len--;
        }
        if (*p == '\n') {
            p++;
        }
        if (len == 0) {
            continue;
        }
        if (len > 6 && sz_strncmp(line, "token ", 6) == 0) {
            unsigned long n = len - 6;
            if (n >= sizeof(req->token)) {
                return -1;
            }
            memcpy(req->token, line + 6, n);
            req->token[n] = '\0';
            have_token = 1;
        } else if (len > 4 && sz_strncmp(line, "cmd ", 4) == 0) {
            unsigned long n = len - 4;
            if (n >= sizeof(req->cmd)) {
                return -1;
            }
            memcpy(req->cmd, line + 4, n);
            req->cmd[n] = '\0';
            have_cmd = 1;
        } else if (len >= 4 && sz_strncmp(line, "arg ", 4) == 0) {
            unsigned long n = len - 4;
            if (n >= sizeof(req->arg)) {
                return -1;
            }
            memcpy(req->arg, line + 4, n);
            req->arg[n] = '\0';
        } else {
            return -1;
        }
    }
    return (have_token && have_cmd) ? 0 : -1;
}
