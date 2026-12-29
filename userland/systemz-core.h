#ifndef ZEROS_SYSTEMZ_CORE_H
#define ZEROS_SYSTEMZ_CORE_H

#include <zeros/unistd.h>

#define SZ_VERSION      "1.1"

#define SZ_SERVICES_DIR "/etc/systemz/services"
#define SZ_LOG_DIR      "/var/log/systemz"
#define SZ_RUN_DIR      "/run/systemz"
#define SZ_NOTIFY_DIR   "/run/systemz/notify"
#define SZ_IPC_DIR      "/run/systemz/ipc"
#define SZ_PERSIST_DIR  "/persist"

#define SZ_MAX_SERVICES 16
#define SZ_MAX_ARGS     8
#define SZ_ARG_LEN      64
#define SZ_NAME_LEN     24
#define SZ_MAX_DEPS     8
#define SZ_IPC_TOKEN_LEN 24

struct sz_buf {
    char *data;
    unsigned long cap;
    unsigned long len;
};

struct sz_request {
    char token[SZ_IPC_TOKEN_LEN];
    char cmd[16];
    char arg[SZ_NAME_LEN];
};

void sz_buf_init(struct sz_buf *b, char *data, unsigned long cap);
void sz_buf_putc(struct sz_buf *b, char c);
void sz_buf_puts(struct sz_buf *b, const char *s);
void sz_buf_put_ulong(struct sz_buf *b, unsigned long v);
void sz_buf_put_long(struct sz_buf *b, long v);
void sz_buf_put_hex(struct sz_buf *b, unsigned long v);

unsigned long sz_strlen(const char *s);
int sz_strcmp(const char *a, const char *b);
int sz_strncmp(const char *a, const char *b, unsigned long n);
void sz_strcpy(char *dst, const char *src, unsigned long cap);
int sz_starts_with(const char *s, const char *prefix);
int sz_ends_with(const char *s, const char *suffix);
const char *sz_skip_ws(const char *s);
unsigned long sz_trim_len(const char *s);
int sz_parse_uint(const char *s, unsigned long max, unsigned long *out);
int sz_valid_service_name(const char *name);
void sz_normalize_service_name(const char *in, char *out, unsigned long cap);

int sz_make_request(char *out, unsigned long cap,
                    const struct sz_request *req);
int sz_parse_request(const char *text, struct sz_request *req);

#endif
