#include "systemz-core.h"

#define SZ_INVALID_SLOT -1
#define SZ_LOG_LIMIT 16384UL
#define SZ_LOG_TOTAL_LIMIT 65536UL
#define SZ_JOURNAL_PATH SZ_PERSIST_DIR "/sz-journal.log"
#define SZ_JOURNAL_LIMIT 1400UL
#define SZ_JOURNAL_FILE_MAX 3584UL
#define SZ_JOURNAL_BUF (SZ_JOURNAL_LIMIT + 256UL)
#define SZ_JOURNAL_PAGE_LINES 10UL
#define SZ_START_TIMEOUT_MS 1000UL
#define SZ_STOP_TIMEOUT_MS 1000UL
#define SZ_START_GRACE_MS 20UL
#define SZ_RESTART_WINDOW_MS 30000UL
#define SZ_RESTART_MAX 5
#define SZ_RESTART_DELAY_MAX 600000UL
#define SZ_RESTART_DELAY_MAX_DEFAULT 60000UL
#define SZ_SERVICE_FILE_MAX 2048

enum sz_state {
    SZ_STOPPED = 0,
    SZ_STARTING,
    SZ_RUNNING,
    SZ_STOPPING,
    SZ_FAILED
};

enum sz_restart_policy {
    SZ_RESTART_NO = 0,
    SZ_RESTART_ALWAYS,
    SZ_RESTART_ON_FAILURE
};

enum sz_stream_mode {
    SZ_STREAM_LOG = 0,
    SZ_STREAM_CONSOLE
};

enum sz_service_type {
    SZ_TYPE_SIMPLE = 0,
    SZ_TYPE_NOTIFY,
    SZ_TYPE_ONESHOT
};

struct sz_service {
    char id[SZ_NAME_LEN];
    char name[40];
    char description[64];
    char exec_argv[SZ_MAX_ARGS][SZ_ARG_LEN];
    int exec_argc;
    char stop_argv[4][SZ_ARG_LEN];
    int stop_argc;
    int restart_policy;
    unsigned long restart_delay_ms;
    unsigned long restart_delay_max_ms;
    unsigned int uid;
    int type;
    int remain_after_exit;
    int enabled;
    int config_enabled;
    char working_dir[SZ_ARG_LEN];
    int stdout_mode;
    int stderr_mode;
    char after[SZ_MAX_DEPS][SZ_NAME_LEN];
    int n_after;
    char requires[SZ_MAX_DEPS][SZ_NAME_LEN];
    int n_requires;
    char wants[SZ_MAX_DEPS][SZ_NAME_LEN];
    int n_wants;

    enum sz_state state;
    int pid;
    int pipe_fd;
    unsigned long start_tick;
    unsigned long stop_deadline;
    int stop_force_sent;
    int start_timed_out;
    int restart_pending;
    unsigned long restart_at;
    int restart_count;
    int window_restarts;
    unsigned long restart_window_start;
    int last_status;
    int exit_code;
    int term_signal;
    int config_error;
    char error[96];
    int cycle_reported;
    int ever_loaded;
};

static struct sz_service services[SZ_MAX_SERVICES];
static int service_count;
static int recovery_mode;
static int recovery_pid;
static int recovery_pending;
static unsigned long recovery_at;
static int persist_available;
static int log_write_errors;
static unsigned long log_total_bytes;
static char journal_buf[SZ_JOURNAL_BUF];
static unsigned long journal_len;
static int journal_loaded;
static int orphan_reaped;
static char op_error[128];

static int cmdline_requests_recovery(void)
{
    int fd = open("/proc/cmdline", ZO_RDONLY);
    if (fd < 0) {
        return 0;
    }
    char cmdline[256];
    long n = read(fd, cmdline, sizeof(cmdline) - 1);
    close(fd);
    if (n <= 0) {
        return 0;
    }
    cmdline[n] = '\0';
    const char token[] = "systemz.recovery=1";
    char *p = cmdline;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
            p++;
        }
        char *start = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') {
            p++;
        }
        if ((unsigned long)(p - start) == sizeof(token) - 1 &&
            sz_strncmp(start, token, sizeof(token) - 1) == 0) {
            return 1;
        }
    }
    return 0;
}

#define SZ_STALE_TTL_MS 10000UL
#define SZ_STALE_ORPHAN_GRACE_MS 1000UL
#define SZ_STALE_SCAN_MS 500UL
#define SZ_STALE_MAX 32

struct sz_stale_entry {
    char path[ZEROS_PATH_MAX];
    unsigned long first_seen;
    unsigned int generation;
    int used;
};

static struct sz_stale_entry stale_entries[SZ_STALE_MAX];
static unsigned long last_stale_scan;
static unsigned int stale_generation;

static struct sz_service *find_service(const char *name)
{
    if (name == 0) {
        return 0;
    }
    char norm[SZ_NAME_LEN];
    sz_normalize_service_name(name, norm, sizeof(norm));
    for (int i = 0; i < service_count; i++) {
        if (sz_strcmp(services[i].id, norm) == 0) {
            return &services[i];
        }
    }
    return 0;
}

static struct sz_service *find_service_by_pid(int pid)
{
    if (pid <= 0) {
        return 0;
    }
    for (int i = 0; i < service_count; i++) {
        if (services[i].pid == pid) {
            return &services[i];
        }
    }
    return 0;
}

static const char *state_name(enum sz_state st)
{
    switch (st) {
    case SZ_STOPPED: return "STOPPED";
    case SZ_STARTING: return "STARTING";
    case SZ_RUNNING: return "RUNNING";
    case SZ_STOPPING: return "STOPPING";
    case SZ_FAILED: return "FAILED";
    }
    return "UNKNOWN";
}

static unsigned long now_ms(void)
{
    return ticks() * 10UL;
}

static void set_error(struct sz_service *s, const char *msg)
{
    sz_strcpy(s->error, msg, sizeof(s->error));
}

static int append_file(const char *path, const char *data, unsigned long len);

static void console_line(const char *prefix, const char *a, const char *b)
{
    /* Keep asynchronous diagnostics in the SystemZ log so they never
     * corrupt an interactive kernel shell line on the serial console. */
    struct sz_buf s;
    char buf[192];
    sz_buf_init(&s, buf, sizeof(buf));
    sz_buf_puts(&s, prefix);
    if (a != 0) {
        sz_buf_puts(&s, a);
    }
    if (b != 0) {
        sz_buf_puts(&s, b);
    }
    sz_buf_putc(&s, '\n');
    (void)append_file(SZ_LOG_DIR "/systemz.log", s.data, s.len);
}

static void service_log_path(const struct sz_service *s, char *path,
                             unsigned long cap)
{
    struct sz_buf b;
    sz_buf_init(&b, path, cap);
    sz_buf_puts(&b, SZ_LOG_DIR "/");
    sz_buf_puts(&b, s->id);
    sz_buf_puts(&b, ".log");
}

static void maybe_rotate_log(const char *path)
{
    struct zeros_stat st;
    if (stat(path, &st) != 0 || st.type != ZDT_FILE || st.size < SZ_LOG_LIMIT) {
        return;
    }
    char oldpath[ZEROS_PATH_MAX];
    sz_strcpy(oldpath, path, sizeof(oldpath));
    unsigned long len = sz_strlen(oldpath);
    if (len + 5 >= sizeof(oldpath)) {
        return;
    }
    sz_strcpy(oldpath + len, ".old", sizeof(oldpath) - len);
    struct zeros_stat oldst;
    unsigned long old_size = 0;
    if (stat(oldpath, &oldst) == 0 && oldst.type == ZDT_FILE) {
        old_size = oldst.size;
    }
    int in = open(path, ZO_RDONLY);
    int out = open(oldpath, ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
    if (in >= 0 && out >= 0) {
        char buf[256];
        long n;
        while ((n = read(in, buf, sizeof(buf))) > 0) {
            long off = 0;
            while (off < n) {
                long w = write(out, buf + off, (unsigned long)(n - off));
                if (w <= 0) {
                    break;
                }
                off += w;
            }
        }
    }
    if (in >= 0) close(in);
    if (out >= 0) close(out);
    int tr = open(path, ZO_WRONLY | ZO_TRUNC);
    if (tr >= 0) close(tr);
    /* The rotated copy replaces the old copy while the source is
     * truncated: net change in the directory total is -old_size. */
    if (old_size <= log_total_bytes) {
        log_total_bytes -= old_size;
    } else {
        log_total_bytes = 0;
    }
}

struct log_victim {
    char path[ZEROS_PATH_MAX];
    unsigned long size;
};

static void consider_log_victim(struct log_victim *v, const char *path,
                                unsigned long size)
{
    if (size == 0) {
        return;
    }
    if (size > v->size ||
        (size == v->size && (v->path[0] == '\0' ||
                             sz_strcmp(path, v->path) < 0))) {
        sz_strcpy(v->path, path, sizeof(v->path));
        v->size = size;
    }
}

static unsigned long scan_log_dir(const char *current_path,
                                  struct log_victim *old_other,
                                  struct log_victim *old_any,
                                  struct log_victim *log_other,
                                  struct log_victim *log_any)
{
    old_other->path[0] = '\0'; old_other->size = 0;
    old_any->path[0] = '\0'; old_any->size = 0;
    log_other->path[0] = '\0'; log_other->size = 0;
    log_any->path[0] = '\0'; log_any->size = 0;
    char current_old[ZEROS_PATH_MAX];
    sz_strcpy(current_old, current_path, sizeof(current_old));
    unsigned long clen = sz_strlen(current_old);
    if (clen + 5 < sizeof(current_old)) {
        sz_strcpy(current_old + clen, ".old", sizeof(current_old) - clen);
    } else {
        current_old[0] = '\0';
    }
    unsigned long total = 0;
    int fd = open(SZ_LOG_DIR, ZO_RDONLY);
    if (fd < 0) {
        return 0;
    }
    struct zeros_dirent entries[8];
    for (;;) {
        long n = getdents(fd, entries, sizeof(entries));
        if (n <= 0) {
            break;
        }
        unsigned long got = (unsigned long)n / sizeof(entries[0]);
        for (unsigned long i = 0; i < got; i++) {
            const char *name = entries[i].name;
            int is_old = sz_ends_with(name, ".log.old");
            int is_log = !is_old && sz_ends_with(name, ".log");
            if (!is_old && !is_log) {
                continue;
            }
            char path[ZEROS_PATH_MAX];
            struct sz_buf pb;
            sz_buf_init(&pb, path, sizeof(path));
            sz_buf_puts(&pb, SZ_LOG_DIR "/");
            sz_buf_puts(&pb, name);
            struct zeros_stat st;
            if (stat(path, &st) != 0 || st.type != ZDT_FILE) {
                continue;
            }
            total += st.size;
            if (is_old) {
                consider_log_victim(old_any, path, st.size);
                if (sz_strcmp(path, current_old) != 0) {
                    consider_log_victim(old_other, path, st.size);
                }
            } else {
                consider_log_victim(log_any, path, st.size);
                if (sz_strcmp(path, current_path) != 0) {
                    consider_log_victim(log_other, path, st.size);
                }
            }
        }
    }
    close(fd);
    return total;
}

static void enforce_log_quota(const char *current_path,
                              unsigned long incoming)
{
    for (int attempt = 0; attempt < 128; attempt++) {
        struct log_victim old_other, old_any, log_other, log_any;
        unsigned long total = scan_log_dir(current_path, &old_other, &old_any,
                                           &log_other, &log_any);
        log_total_bytes = total;
        if (total + incoming <= SZ_LOG_TOTAL_LIMIT) {
            return;
        }
        const char *victim = 0;
        if (old_other.size > 0) {
            victim = old_other.path;
        } else if (log_other.size > 0) {
            victim = log_other.path;
        } else if (old_any.size > 0) {
            victim = old_any.path;
        } else if (log_any.size > 0) {
            victim = log_any.path;
        } else {
            return;
        }
        int tfd = open(victim, ZO_WRONLY | ZO_TRUNC);
        if (tfd < 0) {
            log_write_errors++;
            return;
        }
        close(tfd);
    }
    log_total_bytes = 0;
}

static int append_file(const char *path, const char *data, unsigned long len)
{
    if (len == 0) {
        return 0;
    }
    maybe_rotate_log(path);
    if (log_total_bytes + len > SZ_LOG_TOTAL_LIMIT) {
        enforce_log_quota(path, len);
    }
    int fd = open(path, ZO_CREAT | ZO_WRONLY | ZO_APPEND);
    if (fd < 0) {
        log_write_errors++;
        return -1;
    }
    unsigned long off = 0;
    int rc = 0;
    while (off < len) {
        long w = write(fd, data + off, len - off);
        if (w <= 0) {
            rc = -1;
            log_write_errors++;
            break;
        }
        off += (unsigned long)w;
        log_total_bytes += (unsigned long)w;
    }
    close(fd);
    return rc;
}

static void journal_rewrite(void)
{
    int fd = open(SZ_JOURNAL_PATH, ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
    if (fd < 0) {
        log_write_errors++;
        return;
    }
    unsigned long off = 0;
    while (off < journal_len) {
        long w = write(fd, journal_buf + off, journal_len - off);
        if (w <= 0) {
            log_write_errors++;
            break;
        }
        off += (unsigned long)w;
    }
    close(fd);
}

static void journal_append_msg(const char *msg)
{
    if (!persist_available || !journal_loaded) {
        return;
    }
    char entry[256];
    struct sz_buf eb;
    sz_buf_init(&eb, entry, sizeof(entry));
    sz_buf_put_ulong(&eb, now_ms());
    sz_buf_puts(&eb, " ");
    sz_buf_puts(&eb, msg);
    sz_buf_putc(&eb, '\n');
    unsigned long elen = eb.len;
    if (elen > SZ_JOURNAL_LIMIT) {
        elen = SZ_JOURNAL_LIMIT;
    }
    if (journal_len + elen > SZ_JOURNAL_LIMIT) {
        unsigned long excess = journal_len + elen - SZ_JOURNAL_LIMIT;
        unsigned long cut = excess;
        while (cut < journal_len && journal_buf[cut] != '\n') {
            cut++;
        }
        if (cut < journal_len) {
            cut++;
        }
        if (cut > journal_len) {
            cut = journal_len;
        }
        unsigned long rem = journal_len - cut;
        for (unsigned long i = 0; i < rem; i++) {
            journal_buf[i] = journal_buf[cut + i];
        }
        journal_len = rem;
    }
    if (journal_len + elen > SZ_JOURNAL_LIMIT) {
        unsigned long drop = journal_len + elen - SZ_JOURNAL_LIMIT;
        if (drop > journal_len) {
            drop = journal_len;
        }
        for (unsigned long i = 0; i + drop < journal_len; i++) {
            journal_buf[i] = journal_buf[i + drop];
        }
        journal_len -= drop;
    }
    for (unsigned long i = 0; i < elen; i++) {
        journal_buf[journal_len++] = entry[i];
    }
    journal_buf[journal_len] = '\0';
    journal_rewrite();
}

static void journal_load(void)
{
    journal_loaded = 1;
    journal_len = 0;
    journal_buf[0] = '\0';
    if (!persist_available) {
        return;
    }
    int fd = open(SZ_JOURNAL_PATH, ZO_RDONLY);
    if (fd < 0) {
        return;
    }
    char raw[SZ_JOURNAL_FILE_MAX + 16];
    long n = read(fd, raw, SZ_JOURNAL_FILE_MAX);
    close(fd);
    if (n <= 0) {
        return;
    }
    unsigned long len = (unsigned long)n;
    if (len > SZ_JOURNAL_FILE_MAX) {
        len = SZ_JOURNAL_FILE_MAX;
    }
    unsigned long start = 0;
    if (len > SZ_JOURNAL_LIMIT) {
        start = len - SZ_JOURNAL_LIMIT;
        while (start < len && raw[start] != '\n') {
            start++;
        }
        if (start < len) {
            start++;
        }
    }
    for (unsigned long i = start; i < len && journal_len < SZ_JOURNAL_LIMIT; i++) {
        journal_buf[journal_len++] = raw[i];
    }
    journal_buf[journal_len] = '\0';
}

static void service_log_append(const struct sz_service *s, const char *data,
                               unsigned long len)
{
    char path[ZEROS_PATH_MAX];
    service_log_path(s, path, sizeof(path));
    (void)append_file(path, data, len);
}

static void syslog_line(const char *msg)
{
    char buf[512];
    struct sz_buf b;
    sz_buf_init(&b, buf, sizeof(buf));
    sz_buf_put_ulong(&b, now_ms());
    sz_buf_puts(&b, " ");
    sz_buf_puts(&b, msg);
    sz_buf_putc(&b, '\n');
    (void)append_file(SZ_LOG_DIR "/systemz.log", b.data, b.len);
    journal_append_msg(msg);
}

static void syslog_service_event(const struct sz_service *s, const char *what)
{
    char msg[256];
    struct sz_buf b;
    sz_buf_init(&b, msg, sizeof(msg));
    sz_buf_puts(&b, what);
    sz_buf_puts(&b, " ");
    sz_buf_puts(&b, s->id);
    syslog_line(msg);
}

static int tokenize_line(const char *value, char out[][SZ_ARG_LEN],
                         int max_tokens)
{
    int count = 0;
    const char *p = value;
    while (*p != '\0') {
        p = sz_skip_ws(p);
        if (*p == '\0') {
            break;
        }
        if (count >= max_tokens) {
            return -1;
        }
        int out_len = 0;
        int quote = 0;
        if (*p == '"') {
            quote = 1;
            p++;
        }
        while (*p != '\0') {
            if (quote) {
                if (*p == '"') {
                    p++;
                    quote = 0;
                    break;
                }
            } else if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
                break;
            }
            if (out_len + 1 >= SZ_ARG_LEN) {
                return -1;
            }
            out[count][out_len++] = *p++;
        }
        if (quote) {
            return -1;
        }
        out[count][out_len] = '\0';
        if (out_len == 0) {
            return -1;
        }
        count++;
    }
    return count;
}

static int add_dep(char deps[][SZ_NAME_LEN], int *count, const char *value)
{
    const char *p = value;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == ',') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        const char *start = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != ',') {
            p++;
        }
        char raw[SZ_NAME_LEN + 8];
        unsigned long len = (unsigned long)(p - start);
        if (len == 0 || len >= sizeof(raw)) {
            return -1;
        }
        memcpy(raw, start, len);
        raw[len] = '\0';
        char norm[SZ_NAME_LEN];
        sz_normalize_service_name(raw, norm, sizeof(norm));
        if (!sz_valid_service_name(norm)) {
            return -1;
        }
        int duplicate = 0;
        for (int i = 0; i < *count; i++) {
            if (sz_strcmp(deps[i], norm) == 0) {
                duplicate = 1;
            }
        }
        if (!duplicate) {
            if (*count >= SZ_MAX_DEPS) {
                return -1;
            }
            sz_strcpy(deps[*count], norm, SZ_NAME_LEN);
            (*count)++;
        }
    }
    return 0;
}

static void parse_error(struct sz_service *s, int line_no, const char *what)
{
    if (s->config_error) {
        return;
    }
    s->config_error = 1;
    struct sz_buf b;
    sz_buf_init(&b, s->error, sizeof(s->error));
    sz_buf_puts(&b, "line ");
    sz_buf_put_long(&b, line_no);
    sz_buf_puts(&b, ": ");
    sz_buf_puts(&b, what);
}

static int parse_service_file(struct sz_service *s, const char *data,
                              unsigned long len)
{
    int line_no = 0;
    int in_service = 0;
    int remain_line = 0;
    const char *p = data;
    const char *end = data + len;
    while (p < end) {
        line_no++;
        const char *lstart = p;
        while (p < end && *p != '\n') {
            p++;
        }
        unsigned long llen = (unsigned long)(p - lstart);
        if (p < end && *p == '\n') {
            p++;
        }
        if (llen > 0 && lstart[llen - 1] == '\r') {
            llen--;
        }
        while (llen > 0 && (lstart[0] == ' ' || lstart[0] == '\t')) {
            lstart++;
            llen--;
        }
        if (llen == 0 || lstart[0] == '#' || lstart[0] == ';') {
            continue;
        }
        if (llen >= 160) {
            parse_error(s, line_no, "line too long");
            return -1;
        }
        char line[160];
        memcpy(line, lstart, llen);
        line[llen] = '\0';
        if (line[0] == '[') {
            if (sz_strcmp(line, "[Service]") == 0) {
                in_service = 1;
            } else {
                parse_error(s, line_no, "unsupported section");
                return -1;
            }
            continue;
        }
        if (!in_service) {
            parse_error(s, line_no, "key outside [Service]");
            return -1;
        }
        char *eq = strchr(line, '=');
        if (eq == 0) {
            parse_error(s, line_no, "expected Key=Value");
            return -1;
        }
        *eq = '\0';
        char *key = (char *)sz_skip_ws(line);
        unsigned long klen = sz_trim_len(key);
        key[klen] = '\0';
        char *value = (char *)sz_skip_ws(eq + 1);
        unsigned long vlen = sz_trim_len(value);
        value[vlen] = '\0';
        if (klen == 0) {
            parse_error(s, line_no, "empty key");
            return -1;
        }
        if (sz_strcmp(key, "Name") == 0) {
            sz_strcpy(s->name, value, sizeof(s->name));
        } else if (sz_strcmp(key, "Description") == 0) {
            sz_strcpy(s->description, value, sizeof(s->description));
        } else if (sz_strcmp(key, "ExecStart") == 0) {
            int n = tokenize_line(value, s->exec_argv, SZ_MAX_ARGS);
            if (n <= 0) {
                parse_error(s, line_no, "invalid ExecStart");
                return -1;
            }
            s->exec_argc = n;
        } else if (sz_strcmp(key, "ExecStop") == 0) {
            int n = tokenize_line(value, s->stop_argv, 4);
            if (n < 0) {
                parse_error(s, line_no, "invalid ExecStop");
                return -1;
            }
            s->stop_argc = n;
        } else if (sz_strcmp(key, "Type") == 0) {
            if (sz_strcmp(value, "simple") == 0) {
                s->type = SZ_TYPE_SIMPLE;
            } else if (sz_strcmp(value, "notify") == 0) {
                s->type = SZ_TYPE_NOTIFY;
            } else if (sz_strcmp(value, "oneshot") == 0) {
                s->type = SZ_TYPE_ONESHOT;
            } else {
                parse_error(s, line_no, "invalid Type");
                return -1;
            }
        } else if (sz_strcmp(key, "RemainAfterExit") == 0) {
            if (sz_strcmp(value, "yes") == 0) {
                s->remain_after_exit = 1;
            } else if (sz_strcmp(value, "no") == 0) {
                s->remain_after_exit = 0;
            } else {
                parse_error(s, line_no, "invalid RemainAfterExit");
                return -1;
            }
            remain_line = line_no;
        } else if (sz_strcmp(key, "Restart") == 0) {
            if (sz_strcmp(value, "no") == 0) {
                s->restart_policy = SZ_RESTART_NO;
            } else if (sz_strcmp(value, "always") == 0) {
                s->restart_policy = SZ_RESTART_ALWAYS;
            } else if (sz_strcmp(value, "on-failure") == 0) {
                s->restart_policy = SZ_RESTART_ON_FAILURE;
            } else {
                parse_error(s, line_no, "invalid Restart policy");
                return -1;
            }
        } else if (sz_strcmp(key, "RestartDelay") == 0) {
            unsigned long v = 0;
            if (sz_parse_uint(value, SZ_RESTART_DELAY_MAX, &v) != 0) {
                parse_error(s, line_no, "invalid RestartDelay");
                return -1;
            }
            s->restart_delay_ms = v;
        } else if (sz_strcmp(key, "RestartDelayMax") == 0) {
            unsigned long v = 0;
            if (sz_parse_uint(value, SZ_RESTART_DELAY_MAX, &v) != 0) {
                parse_error(s, line_no, "invalid RestartDelayMax");
                return -1;
            }
            s->restart_delay_max_ms = v;
        } else if (sz_strcmp(key, "Enabled") == 0) {
            if (sz_strcmp(value, "true") == 0 || sz_strcmp(value, "yes") == 0 ||
                sz_strcmp(value, "1") == 0) {
                s->config_enabled = 1;
            } else if (sz_strcmp(value, "false") == 0 ||
                       sz_strcmp(value, "no") == 0 ||
                       sz_strcmp(value, "0") == 0) {
                s->config_enabled = 0;
            } else {
                parse_error(s, line_no, "invalid Enabled value");
                return -1;
            }
            s->enabled = s->config_enabled;
        } else if (sz_strcmp(key, "WorkingDirectory") == 0) {
            if (value[0] != '/' || sz_strlen(value) >= sizeof(s->working_dir)) {
                parse_error(s, line_no, "invalid WorkingDirectory");
                return -1;
            }
            struct zeros_stat st;
            if (stat(value, &st) != 0 || st.type != ZDT_DIR) {
                parse_error(s, line_no, "WorkingDirectory does not exist");
                return -1;
            }
            sz_strcpy(s->working_dir, value, sizeof(s->working_dir));
        } else if (sz_strcmp(key, "StandardOutput") == 0 ||
                   sz_strcmp(key, "StandardError") == 0) {
            int mode;
            if (sz_strcmp(value, "log") == 0) {
                mode = SZ_STREAM_LOG;
            } else if (sz_strcmp(value, "console") == 0) {
                mode = SZ_STREAM_CONSOLE;
            } else {
                parse_error(s, line_no, "invalid standard stream target");
                return -1;
            }
            if (key[8] == 'O' || sz_strcmp(key, "StandardOutput") == 0) {
                s->stdout_mode = mode;
            } else {
                s->stderr_mode = mode;
            }
        } else if (sz_strcmp(key, "User") == 0) {
            if (sz_strcmp(value, "root") == 0 || sz_strcmp(value, "0") == 0) {
                s->uid = 0;
            } else {
                unsigned long uid = 0;
                if (sz_parse_uint(value, 65535UL, &uid) != 0 || uid == 0) {
                    parse_error(s, line_no, "invalid User");
                    return -1;
                }
                s->uid = (unsigned int)uid;
            }
        } else if (sz_strcmp(key, "After") == 0) {
            if (add_dep(s->after, &s->n_after, value) != 0) {
                parse_error(s, line_no, "invalid After list");
                return -1;
            }
        } else if (sz_strcmp(key, "Requires") == 0) {
            if (add_dep(s->requires, &s->n_requires, value) != 0) {
                parse_error(s, line_no, "invalid Requires list");
                return -1;
            }
        } else if (sz_strcmp(key, "Wants") == 0) {
            if (add_dep(s->wants, &s->n_wants, value) != 0) {
                parse_error(s, line_no, "invalid Wants list");
                return -1;
            }
        } else {
            char err[96];
            struct sz_buf b;
            sz_buf_init(&b, err, sizeof(err));
            sz_buf_puts(&b, "unknown key ");
            sz_buf_puts(&b, key);
            parse_error(s, line_no, err);
            return -1;
        }
    }
    if (!in_service) {
        parse_error(s, line_no, "missing [Service] section");
        return -1;
    }
    if (remain_line > 0 && s->type != SZ_TYPE_ONESHOT) {
        parse_error(s, remain_line, "RemainAfterExit requires Type=oneshot");
        return -1;
    }
    if (s->exec_argc == 0) {
        parse_error(s, line_no, "missing ExecStart");
        return -1;
    }
    struct zeros_stat st;
    if (stat(s->exec_argv[0], &st) != 0 || st.type != ZDT_FILE) {
        parse_error(s, line_no, "ExecStart binary not found");
        return -1;
    }
    return 0;
}

static int read_file_text(const char *path, char *buf, unsigned long cap)
{
    int fd = open(path, ZO_RDONLY);
    if (fd < 0) {
        return fd;
    }
    unsigned long total = 0;
    for (;;) {
        if (total + 1 >= cap) {
            close(fd);
            return -ZE_RANGE;
        }
        long n = read(fd, buf + total, cap - 1 - total);
        if (n < 0) {
            close(fd);
            return (int)n;
        }
        if (n == 0) {
            break;
        }
        total += (unsigned long)n;
    }
    close(fd);
    buf[total] = '\0';
    return (int)total;
}

static void persist_override(struct sz_service *s)
{
    char path[ZEROS_PATH_MAX];
    struct sz_buf b;
    sz_buf_init(&b, path, sizeof(path));
    sz_buf_puts(&b, SZ_PERSIST_DIR "/sz-");
    sz_buf_puts(&b, s->id);
    sz_buf_puts(&b, ".en");
    int fd = open(path, ZO_RDONLY);
    if (fd < 0) {
        return;
    }
    char c = 0;
    long n = read(fd, &c, 1);
    close(fd);
    if (n == 1) {
        if (c == '1') {
            s->enabled = 1;
        } else if (c == '0') {
            s->enabled = 0;
        }
    }
}

static int persist_enabled(const struct sz_service *s, int enabled)
{
    if (!persist_available) {
        return -ZE_IO;
    }
    char path[ZEROS_PATH_MAX];
    struct sz_buf b;
    sz_buf_init(&b, path, sizeof(path));
    sz_buf_puts(&b, SZ_PERSIST_DIR "/sz-");
    sz_buf_puts(&b, s->id);
    sz_buf_puts(&b, ".en");
    int fd = open(path, ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
    if (fd < 0) {
        return -1;
    }
    char data[2];
    data[0] = enabled ? '1' : '0';
    data[1] = '\n';
    long w = write(fd, data, 2);
    close(fd);
    return w == 2 ? 0 : -1;
}

static void load_services(void)
{
    int fd = open(SZ_SERVICES_DIR, ZO_RDONLY);
    if (fd < 0) {
        recovery_mode = 1;
        char msg[160];
        struct sz_buf b;
        sz_buf_init(&b, msg, sizeof(msg));
        sz_buf_puts(&b, "cannot open " SZ_SERVICES_DIR "; recovery mode enabled");
        syslog_line(msg);
        console_line("[systemz] ", msg, 0);
        return;
    }
    struct zeros_dirent entries[8];
    for (;;) {
        long n = getdents(fd, entries, sizeof(entries));
        if (n <= 0) {
            break;
        }
        unsigned long count = (unsigned long)n / sizeof(entries[0]);
        for (unsigned long i = 0; i < count; i++) {
            const char *fname = entries[i].name;
            if (!sz_ends_with(fname, ".service")) {
                continue;
            }
            if (service_count >= SZ_MAX_SERVICES) {
                syslog_line("too many service files; remaining ignored");
                break;
            }
            char id[SZ_NAME_LEN];
            unsigned long flen = sz_strlen(fname);
            if (flen - 8 >= sizeof(id)) {
                syslog_line("service filename too long");
                continue;
            }
            memcpy(id, fname, flen - 8);
            id[flen - 8] = '\0';
            if (!sz_valid_service_name(id)) {
                syslog_line("invalid service filename ignored");
                continue;
            }
            struct sz_service *s = &services[service_count];
            memset(s, 0, sizeof(*s));
            sz_strcpy(s->id, id, sizeof(s->id));
            sz_strcpy(s->name, id, sizeof(s->name));
            sz_strcpy(s->working_dir, "/", sizeof(s->working_dir));
            s->restart_delay_ms = 100;
            s->restart_delay_max_ms = SZ_RESTART_DELAY_MAX_DEFAULT;
            s->uid = 0;
            s->type = SZ_TYPE_SIMPLE;
            s->remain_after_exit = 0;
            s->stdout_mode = SZ_STREAM_LOG;
            s->stderr_mode = SZ_STREAM_LOG;
            s->enabled = 0;
            s->config_enabled = 0;
            s->state = SZ_STOPPED;
            s->pid = -1;
            s->pipe_fd = -1;
            s->ever_loaded = 1;
            char path[ZEROS_PATH_MAX];
            struct sz_buf pb;
            sz_buf_init(&pb, path, sizeof(path));
            sz_buf_puts(&pb, SZ_SERVICES_DIR "/");
            sz_buf_puts(&pb, fname);
            char data[SZ_SERVICE_FILE_MAX + 1];
            int len = read_file_text(path, data, sizeof(data));
            if (len < 0) {
                struct sz_buf eb;
                sz_buf_init(&eb, s->error, sizeof(s->error));
                sz_buf_puts(&eb, "cannot read service file: ");
                sz_buf_put_long(&eb, len);
                s->config_error = 1;
            } else {
                (void)parse_service_file(s, data, (unsigned long)len);
            }
            if (s->config_error) {
                struct sz_buf eb;
                char msg[224];
                sz_buf_init(&eb, msg, sizeof(msg));
                sz_buf_puts(&eb, "invalid config ");
                sz_buf_puts(&eb, s->id);
                sz_buf_puts(&eb, ": ");
                sz_buf_puts(&eb, s->error);
                syslog_line(msg);
                console_line("[systemz] invalid config ", s->id, 0);
            } else {
                persist_override(s);
            }
            service_count++;
        }
    }
    close(fd);
}

static int dep_color[SZ_MAX_SERVICES];
static int dep_stack[SZ_MAX_SERVICES];
static int dep_top;

static int service_has_dep(const struct sz_service *s, const char *name)
{
    for (int i = 0; i < s->n_after; i++) {
        if (sz_strcmp(s->after[i], name) == 0) return 1;
    }
    for (int i = 0; i < s->n_requires; i++) {
        if (sz_strcmp(s->requires[i], name) == 0) return 1;
    }
    for (int i = 0; i < s->n_wants; i++) {
        if (sz_strcmp(s->wants[i], name) == 0) return 1;
    }
    return 0;
}

static void mark_cycle(int index)
{
    for (int i = 0; i < dep_top; i++) {
        if (dep_stack[i] == index) {
            for (int j = i; j < dep_top; j++) {
                struct sz_service *s = &services[dep_stack[j]];
                if (!s->cycle_reported) {
                    s->cycle_reported = 1;
                    s->config_error = 1;
                    set_error(s, "dependency cycle");
                    char msg[128];
                    struct sz_buf b;
                    sz_buf_init(&b, msg, sizeof(msg));
                    sz_buf_puts(&b, "dependency cycle involving ");
                    sz_buf_puts(&b, s->id);
                    syslog_line(msg);
                }
            }
            break;
        }
    }
}

static void dep_dfs(int index)
{
    dep_color[index] = 1;
    dep_stack[dep_top++] = index;
    struct sz_service *s = &services[index];
    for (int d = 0; d < service_count; d++) {
        if (d == index) {
            continue;
        }
        if (service_has_dep(s, services[d].id)) {
            if (dep_color[d] == 0) {
                dep_dfs(d);
            } else if (dep_color[d] == 1) {
                mark_cycle(d);
            }
        }
    }
    dep_top--;
    dep_color[index] = 2;
}

static void validate_dependency_graph(void)
{
    memset(dep_color, 0, sizeof(dep_color));
    dep_top = 0;
    for (int i = 0; i < service_count; i++) {
        if (dep_color[i] == 0) {
            dep_dfs(i);
        }
    }
    for (int i = 0; i < service_count; i++) {
        struct sz_service *s = &services[i];
        for (int r = 0; r < s->n_requires; r++) {
            if (find_service(s->requires[r]) == 0) {
                char msg[160];
                struct sz_buf b;
                sz_buf_init(&b, msg, sizeof(msg));
                sz_buf_puts(&b, "missing required dependency ");
                sz_buf_puts(&b, s->requires[r]);
                sz_buf_puts(&b, " for ");
                sz_buf_puts(&b, s->id);
                syslog_line(msg);
            }
        }
    }
}

static int send_service_signal(struct sz_service *s, int sig)
{
    if (s->pid <= 0) {
        return -1;
    }
    if (kill(-s->pid, sig) == 0) {
        return 0;
    }
    return kill(s->pid, sig);
}

static void notify_path_for_pid(int pid, char *path, unsigned long cap)
{
    struct sz_buf b;
    sz_buf_init(&b, path, cap);
    sz_buf_puts(&b, SZ_NOTIFY_DIR "/");
    sz_buf_put_long(&b, pid);
    sz_buf_puts(&b, ".ready");
}

static void unlink_notify_file(int pid)
{
    if (pid <= 0) {
        return;
    }
    char path[ZEROS_PATH_MAX];
    notify_path_for_pid(pid, path, sizeof(path));
    (void)unlink(path);
}

static int notify_file_ready(int pid)
{
    if (pid <= 0) {
        return 0;
    }
    char path[ZEROS_PATH_MAX];
    notify_path_for_pid(pid, path, sizeof(path));
    struct zeros_stat st;
    if (stat(path, &st) != 0 || st.type != ZDT_FILE) {
        return 0;
    }
    int fd = open(path, ZO_RDONLY);
    if (fd < 0) {
        return 0;
    }
    char buf[64];
    long n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) {
        return 0;
    }
    buf[n] = '\0';
    unsigned long len = (unsigned long)n;
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' ||
                       buf[len - 1] == ' ' || buf[len - 1] == '\t')) {
        len--;
    }
    return len == 7 && memcmp(buf, "READY=1", 7) == 0;
}

static void close_pipe_fd(struct sz_service *s)
{
    if (s->pipe_fd >= 0) {
        close(s->pipe_fd);
        s->pipe_fd = -1;
    }
}

static void drain_service_pipe(struct sz_service *s)
{
    if (s->pipe_fd < 0) {
        return;
    }
    char buf[512];
    for (int rounds = 0; rounds < 32; rounds++) {
        long n = read(s->pipe_fd, buf, sizeof(buf));
        if (n > 0) {
            service_log_append(s, buf, (unsigned long)n);
            continue;
        }
        if (n == 0) {
            close_pipe_fd(s);
            return;
        }
        if (n == -ZE_AGAIN) {
            return;
        }
        close_pipe_fd(s);
        return;
    }
}

static int spawn_service(struct sz_service *s)
{
    int want_pipe = (s->stdout_mode == SZ_STREAM_LOG ||
                     s->stderr_mode == SZ_STREAM_LOG);
    int pfd[2] = { -1, -1 };
    if (want_pipe) {
        if (pipe(pfd) != 0) {
            set_error(s, "pipe failed");
            s->state = SZ_FAILED;
            return -1;
        }
    }
    int pid = fork();
    if (pid < 0) {
        if (want_pipe) {
            close(pfd[0]);
            close(pfd[1]);
        }
        set_error(s, "fork failed");
        s->state = SZ_FAILED;
        return -1;
    }
    if (pid == 0) {
        (void)setpgid(0, 0);
        if (s->uid != 0 && setuid(s->uid) != 0) {
            const char *msg = "systemz: setuid failed\n";
            (void)write(2, msg, sz_strlen(msg));
            _exit(126);
        }
        int nullfd = open("/dev/null", ZO_RDONLY);
        if (nullfd >= 0) {
            dup2(nullfd, 0);
            if (nullfd > 2) {
                close(nullfd);
            }
        }
        if (want_pipe) {
            if (s->stdout_mode == SZ_STREAM_LOG) {
                dup2(pfd[1], 1);
            }
            if (s->stderr_mode == SZ_STREAM_LOG) {
                dup2(pfd[1], 2);
            }
        }
        for (int fd = 3; fd < ZEROS_MAX_FDS; fd++) {
            close(fd);
        }
        if (s->working_dir[0] != '\0' && chdir(s->working_dir) != 0) {
            const char *msg = "systemz-test: chdir failed\n";
            (void)write(2, msg, sz_strlen(msg));
            _exit(126);
        }
        char *av[ZEROS_ARG_MAX + 1];
        int argc = s->exec_argc;
        if (argc > ZEROS_ARG_MAX) {
            argc = ZEROS_ARG_MAX;
        }
        for (int i = 0; i < argc; i++) {
            av[i] = s->exec_argv[i];
        }
        av[argc] = 0;
        (void)execve(av[0], av);
        const char *msg = "systemz: exec failed\n";
        (void)write(2, msg, sz_strlen(msg));
        _exit(127);
    }
    if (want_pipe) {
        close(pfd[1]);
        (void)fcntl(pfd[0], ZFC_SETFL, ZO_NONBLOCK);
        s->pipe_fd = pfd[0];
    } else {
        s->pipe_fd = -1;
    }
    s->pid = pid;
    s->state = SZ_STARTING;
    s->start_tick = now_ms();
    s->stop_deadline = 0;
    s->stop_force_sent = 0;
    s->start_timed_out = 0;
    s->restart_pending = 0;
    s->last_status = 0;
    s->exit_code = 0;
    s->term_signal = 0;
    set_error(s, "");
    return 0;
}

static unsigned long restart_delay_for_attempt(const struct sz_service *s,
                                               int attempt)
{
    unsigned long delay = s->restart_delay_ms;
    if (delay == 0) {
        return 0;
    }
    unsigned long max = s->restart_delay_max_ms;
    if (delay > max) {
        delay = max;
    }
    for (int i = 1; i < attempt; i++) {
        if (delay >= max || delay > max / 2) {
            delay = max;
            break;
        }
        delay *= 2;
    }
    if (delay > max) {
        delay = max;
    }
    return delay;
}

static void handle_service_exit(struct sz_service *s, int status)
{
    s->last_status = status;
    if (status >= 128) {
        s->exit_code = -1;
        s->term_signal = status - 128;
    } else {
        s->exit_code = status;
        s->term_signal = 0;
    }
    int success = (status == 0);
    if (s->state == SZ_STOPPING && !s->start_timed_out) {
        s->state = SZ_STOPPED;
        char msg[64];
        struct sz_buf b;
        sz_buf_init(&b, msg, sizeof(msg));
        sz_buf_puts(&b, "stopped status=");
        sz_buf_put_long(&b, status);
        syslog_service_event(s, msg);
        return;
    }
    int timed_out = (s->state == SZ_STOPPING && s->start_timed_out);
    if (timed_out) {
        s->error[0] = '\0';
        set_error(s, "start timeout");
        syslog_service_event(s, "start timeout");
    }
    if (s->type == SZ_TYPE_ONESHOT && success && !timed_out) {
        s->restart_pending = 0;
        s->error[0] = '\0';
        if (s->remain_after_exit) {
            s->state = SZ_RUNNING;
            syslog_service_event(s, "oneshot active");
        } else {
            s->state = SZ_STOPPED;
            syslog_service_event(s, "exited cleanly");
        }
        return;
    }
    int want_restart = 0;
    if (s->restart_policy == SZ_RESTART_ALWAYS) {
        want_restart = 1;
    } else if (s->restart_policy == SZ_RESTART_ON_FAILURE && !success) {
        want_restart = 1;
    }
    unsigned long now = now_ms();
    if (want_restart) {
        if (s->restart_window_start == 0 ||
            now - s->restart_window_start > SZ_RESTART_WINDOW_MS) {
            s->restart_window_start = now;
            s->window_restarts = 0;
        }
        if (s->window_restarts >= SZ_RESTART_MAX) {
            s->state = SZ_FAILED;
            s->restart_pending = 0;
            set_error(s, "restart limit reached");
            syslog_service_event(s, "restart limit reached");
            console_line("[systemz] restart limit ", s->id, 0);
        } else {
            s->restart_count++;
            s->window_restarts++;
            unsigned long delay =
                restart_delay_for_attempt(s, s->window_restarts);
            s->state = SZ_FAILED;
            s->restart_pending = 1;
            s->restart_at = now + delay;
            set_error(s, "restart scheduled");
            char ev[80];
            struct sz_buf eb;
            sz_buf_init(&eb, ev, sizeof(ev));
            sz_buf_puts(&eb, "restart scheduled delay=");
            sz_buf_put_ulong(&eb, delay);
            syslog_service_event(s, ev);
        }
        return;
    }
    s->restart_pending = 0;
    if (timed_out) {
        s->state = SZ_FAILED;
        return;
    }
    if (success) {
        s->state = SZ_STOPPED;
        syslog_service_event(s, "exited cleanly");
    } else {
        s->state = SZ_FAILED;
        char msg[80];
        struct sz_buf b;
        sz_buf_init(&b, msg, sizeof(msg));
        sz_buf_puts(&b, "failed status=");
        sz_buf_put_long(&b, status);
        set_error(s, msg);
        syslog_service_event(s, msg);
    }
}

static void schedule_recovery_shell(unsigned long delay_ms)
{
    if (recovery_pid > 0 || recovery_pending) {
        return;
    }
    recovery_pending = 1;
    recovery_at = now_ms() + delay_ms;
}

static void spawn_recovery_shell(void)
{
    recovery_pending = 0;
    recovery_at = 0;
    int pid = fork();
    if (pid < 0) {
        syslog_line("recovery shell fork failed");
        return;
    }
    if (pid == 0) {
        /* Keep console fds 0/1/2; drop inherited service pipes and files. */
        for (int fd = 3; fd < ZEROS_MAX_FDS; fd++) {
            close(fd);
        }
        char *av[2];
        av[0] = (char *)"systemz-recovery";
        av[1] = 0;
        (void)execve("/bin/systemz-recovery", av);
        const char *msg = "systemz: recovery exec failed\n";
        (void)write(2, msg, sz_strlen(msg));
        _exit(127);
    }
    recovery_pid = pid;
    syslog_line("recovery shell started");
}

static void reap_children(void)
{
    for (;;) {
        int status = 0;
        int pid = waitpid_options(-1, &status, ZWNOHANG);
        if (pid <= 0) {
            break;
        }
        struct sz_service *s = find_service_by_pid(pid);
        if (s != 0) {
            unlink_notify_file(pid);
            s->pid = -1;
            drain_service_pipe(s);
            close_pipe_fd(s);
            handle_service_exit(s, status);
        } else if (pid == recovery_pid) {
            recovery_pid = -1;
            syslog_line("recovery shell exited");
        } else {
            orphan_reaped++;
        }
    }
}

static void supervisor_tick(void)
{
    reap_children();
    unsigned long now = now_ms();
    for (int i = 0; i < service_count; i++) {
        struct sz_service *s = &services[i];
        if (s->pipe_fd >= 0) {
            drain_service_pipe(s);
        }
        if (s->pid > 0) {
            if (s->state == SZ_STARTING &&
                now - s->start_tick >= SZ_START_TIMEOUT_MS) {
                s->start_timed_out = 1;
                s->state = SZ_STOPPING;
                s->stop_deadline = now + 200;
                s->stop_force_sent = 0;
                (void)send_service_signal(s, ZSIGKILL);
            } else if (s->state == SZ_STARTING &&
                       s->type == SZ_TYPE_NOTIFY) {
                if (notify_file_ready(s->pid)) {
                    s->state = SZ_RUNNING;
                    unlink_notify_file(s->pid);
                    syslog_service_event(s, "notify ready");
                }
            } else if (s->state == SZ_STARTING &&
                       s->type == SZ_TYPE_SIMPLE &&
                       now - s->start_tick >= SZ_START_GRACE_MS) {
                s->state = SZ_RUNNING;
            } else if (s->state == SZ_STOPPING && !s->stop_force_sent &&
                       now >= s->stop_deadline) {
                (void)send_service_signal(s, ZSIGKILL);
                s->stop_force_sent = 1;
            }
        } else if (s->restart_pending && s->state == SZ_FAILED &&
                   now >= s->restart_at) {
            if (spawn_service(s) == 0) {
                syslog_service_event(s, "restarted");
            }
        }
    }
    if (recovery_pending && now >= recovery_at) {
        spawn_recovery_shell();
    }
}

static int start_service_depth(struct sz_service *s, int depth);

static int wait_service_state(struct sz_service *s, unsigned long timeout_ms)
{
    unsigned long deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        supervisor_tick();
        if (s->state == SZ_RUNNING) {
            return 0;
        }
        if (s->type == SZ_TYPE_ONESHOT && s->state == SZ_STOPPED &&
            s->exit_code == 0 && s->last_status == 0 &&
            s->error[0] == '\0') {
            return 0;
        }
        if (s->state == SZ_STARTING || s->state == SZ_STOPPING) {
            sleep_ms(10);
            continue;
        }
        return -1;
    }
    return -1;
}

static int start_service_depth(struct sz_service *s, int depth)
{
    if (depth > SZ_MAX_SERVICES) {
        sz_strcpy(op_error, "dependency recursion limit", sizeof(op_error));
        return -1;
    }
    if (s->config_error) {
        struct sz_buf b;
        sz_buf_init(&b, op_error, sizeof(op_error));
        sz_buf_puts(&b, "invalid config for ");
        sz_buf_puts(&b, s->id);
        return -1;
    }
    if (s->state == SZ_RUNNING) {
        return 0;
    }
    if (s->state == SZ_STARTING) {
        return wait_service_state(s, SZ_START_TIMEOUT_MS + 200);
    }
    if (s->state == SZ_STOPPING) {
        unsigned long deadline = now_ms() + SZ_STOP_TIMEOUT_MS + 500;
        while (s->state == SZ_STOPPING && now_ms() < deadline) {
            supervisor_tick();
            sleep_ms(10);
        }
    }
    for (int r = 0; r < s->n_requires; r++) {
        struct sz_service *dep = find_service(s->requires[r]);
        if (dep == 0) {
            struct sz_buf b;
            sz_buf_init(&b, op_error, sizeof(op_error));
            sz_buf_puts(&b, "required dependency ");
            sz_buf_puts(&b, s->requires[r]);
            sz_buf_puts(&b, " not found");
            s->state = SZ_FAILED;
            set_error(s, "required dependency missing");
            syslog_service_event(s, "required dependency missing");
            return -1;
        }
        if (start_service_depth(dep, depth + 1) != 0) {
            struct sz_buf b;
            sz_buf_init(&b, op_error, sizeof(op_error));
            sz_buf_puts(&b, "required dependency ");
            sz_buf_puts(&b, dep->id);
            sz_buf_puts(&b, " failed");
            s->state = SZ_FAILED;
            set_error(s, "required dependency failed");
            syslog_service_event(s, "required dependency failed");
            return -1;
        }
    }
    for (int w = 0; w < s->n_wants; w++) {
        struct sz_service *dep = find_service(s->wants[w]);
        if (dep != 0 && !dep->config_error) {
            (void)start_service_depth(dep, depth + 1);
        }
    }
    if (s->state == SZ_FAILED || s->state == SZ_STOPPED) {
        s->restart_pending = 0;
        s->window_restarts = 0;
        s->restart_window_start = 0;
        if (spawn_service(s) != 0) {
            sz_strcpy(op_error, s->error, sizeof(op_error));
            return -1;
        }
        syslog_service_event(s, "started");
    }
    if (wait_service_state(s, SZ_START_TIMEOUT_MS + 200) != 0) {
        if (s->restart_pending) {
            struct sz_buf b;
            sz_buf_init(&b, op_error, sizeof(op_error));
            sz_buf_puts(&b, s->id);
            sz_buf_puts(&b, " exited; restart scheduled");
        } else {
            struct sz_buf b;
            sz_buf_init(&b, op_error, sizeof(op_error));
            sz_buf_puts(&b, "failed to start ");
            sz_buf_puts(&b, s->id);
            if (s->error[0] != '\0') {
                sz_buf_puts(&b, ": ");
                sz_buf_puts(&b, s->error);
            }
        }
        return -1;
    }
    return 0;
}

static int run_execstop(struct sz_service *s)
{
    if (s->stop_argc <= 0) {
        return 0;
    }
    int pid = fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        (void)setpgid(0, 0);
        int nullfd = open("/dev/null", ZO_RDONLY);
        if (nullfd >= 0) {
            dup2(nullfd, 0);
            if (nullfd > 2) close(nullfd);
        }
        int logfd = open(SZ_LOG_DIR "/systemz.log", ZO_CREAT | ZO_WRONLY | ZO_APPEND);
        if (logfd >= 0) {
            dup2(logfd, 1);
            dup2(logfd, 2);
            if (logfd > 2) close(logfd);
        }
        for (int fd = 3; fd < ZEROS_MAX_FDS; fd++) {
            close(fd);
        }
        char *av[5];
        for (int i = 0; i < s->stop_argc && i < 4; i++) {
            av[i] = s->stop_argv[i];
        }
        av[s->stop_argc < 4 ? s->stop_argc : 4] = 0;
        (void)execve(av[0], av);
        _exit(127);
    }
    unsigned long deadline = now_ms() + 500;
    while (now_ms() < deadline) {
        supervisor_tick();
        if (kill(pid, 0) < 0) {
            return 0;
        }
        sleep_ms(10);
    }
    (void)kill(pid, ZSIGKILL);
    return 0;
}

static int stop_service(struct sz_service *s)
{
    if (s->config_error) {
        struct sz_buf b;
        sz_buf_init(&b, op_error, sizeof(op_error));
        sz_buf_puts(&b, "invalid config for ");
        sz_buf_puts(&b, s->id);
        return -1;
    }
    if (s->pid <= 0) {
        if (s->type == SZ_TYPE_ONESHOT && s->state == SZ_RUNNING &&
            s->stop_argc > 0) {
            (void)run_execstop(s);
        }
        s->restart_pending = 0;
        s->state = SZ_STOPPED;
        s->error[0] = '\0';
        return 0;
    }
    (void)run_execstop(s);
    if (s->pid <= 0) {
        s->restart_pending = 0;
        s->state = SZ_STOPPED;
        return 0;
    }
    s->state = SZ_STOPPING;
    s->start_timed_out = 0;
    s->stop_force_sent = 0;
    s->stop_deadline = now_ms() + SZ_STOP_TIMEOUT_MS;
    (void)send_service_signal(s, ZSIGTERM);
    syslog_service_event(s, "stopping");
    unsigned long deadline = now_ms() + SZ_STOP_TIMEOUT_MS + 1000;
    while (s->state == SZ_STOPPING && s->pid > 0 && now_ms() < deadline) {
        supervisor_tick();
        sleep_ms(10);
    }
    if (s->pid > 0) {
        (void)send_service_signal(s, ZSIGKILL);
        unsigned long kdeadline = now_ms() + 500;
        while (s->pid > 0 && now_ms() < kdeadline) {
            supervisor_tick();
            sleep_ms(10);
        }
    }
    s->state = SZ_STOPPED;
    s->pid = -1;
    s->restart_pending = 0;
    return 0;
}

static void status_body(struct sz_buf *b, struct sz_service *s)
{
    sz_buf_puts(b, "service: ");
    sz_buf_puts(b, s->id);
    sz_buf_putc(b, '\n');
    sz_buf_puts(b, "name: ");
    sz_buf_puts(b, s->name);
    sz_buf_putc(b, '\n');
    sz_buf_puts(b, "description: ");
    sz_buf_puts(b, s->description);
    sz_buf_putc(b, '\n');
    sz_buf_puts(b, "state: ");
    sz_buf_puts(b, s->config_error ? "FAILED" : state_name(s->state));
    sz_buf_putc(b, '\n');
    sz_buf_puts(b, "pid: ");
    sz_buf_put_long(b, s->pid);
    sz_buf_putc(b, '\n');
    sz_buf_puts(b, "user: ");
    sz_buf_put_ulong(b, s->uid);
    sz_buf_putc(b, '\n');
    sz_buf_puts(b, "enabled: ");
    sz_buf_puts(b, s->enabled ? "yes" : "no");
    sz_buf_putc(b, '\n');
    sz_buf_puts(b, "restarts: ");
    sz_buf_put_long(b, s->restart_count);
    sz_buf_putc(b, '\n');
    sz_buf_puts(b, "exit_code: ");
    sz_buf_put_long(b, s->exit_code);
    sz_buf_putc(b, '\n');
    sz_buf_puts(b, "signal: ");
    sz_buf_put_long(b, s->term_signal);
    sz_buf_putc(b, '\n');
    sz_buf_puts(b, "last_status: ");
    sz_buf_put_long(b, s->last_status);
    sz_buf_putc(b, '\n');
    if (s->error[0] != '\0') {
        sz_buf_puts(b, "error: ");
        sz_buf_puts(b, s->error);
        sz_buf_putc(b, '\n');
    }
}

static void list_body(struct sz_buf *b)
{
    for (int i = 0; i < service_count; i++) {
        struct sz_service *s = &services[i];
        sz_buf_puts(b, s->id);
        sz_buf_putc(b, ' ');
        sz_buf_puts(b, s->config_error ? "FAILED" : state_name(s->state));
        sz_buf_puts(b, " enabled=");
        sz_buf_puts(b, s->enabled ? "yes" : "no");
        sz_buf_puts(b, " pid=");
        sz_buf_put_long(b, s->pid);
        sz_buf_puts(b, " user=");
        sz_buf_put_ulong(b, s->uid);
        sz_buf_puts(b, " restarts=");
        sz_buf_put_long(b, s->restart_count);
        sz_buf_puts(b, " exit=");
        sz_buf_put_long(b, s->last_status);
        if (s->config_error) {
            sz_buf_puts(b, " invalid");
        }
        sz_buf_putc(b, '\n');
    }
}

static int handle_request(const struct sz_request *req, struct sz_buf *body)
{
    const char *cmd = req->cmd;
    if (sz_strcmp(cmd, "version") == 0) {
        sz_buf_puts(body, "SystemZ " SZ_VERSION "\n");
        return 0;
    }
    if (sz_strcmp(cmd, "recover") == 0) {
        schedule_recovery_shell(200);
        sz_buf_puts(body, "recovery shell starting\n");
        return 0;
    }
    if (sz_strcmp(cmd, "list") == 0) {
        list_body(body);
        return 0;
    }
    if (sz_strcmp(cmd, "journal") == 0) {
        if (!persist_available) {
            sz_buf_puts(body, "journal unavailable\n");
            return 1;
        }
        if (req->arg[0] != '\0') {
            unsigned long page = 0;
            if (sz_parse_uint(req->arg, 999999UL, &page) != 0 || page == 0) {
                sz_buf_puts(body, "invalid journal page\n");
                return 1;
            }
            unsigned long lines = 0;
            for (unsigned long i = 0; i < journal_len; i++) {
                if (journal_buf[i] == '\n') {
                    lines++;
                }
            }
            unsigned long total = (lines + SZ_JOURNAL_PAGE_LINES - 1) /
                                  SZ_JOURNAL_PAGE_LINES;
            if (total == 0) {
                total = 1;
            }
            if (page > total) {
                sz_buf_puts(body, "invalid journal page\n");
                return 1;
            }
            sz_buf_puts(body, "journal page ");
            sz_buf_put_ulong(body, page);
            sz_buf_putc(body, '/');
            sz_buf_put_ulong(body, total);
            sz_buf_putc(body, '\n');
            if (lines == 0) {
                sz_buf_puts(body, "journal empty\n");
                return 0;
            }
            unsigned long first_line = (page - 1) * SZ_JOURNAL_PAGE_LINES;
            unsigned long last_line = first_line + SZ_JOURNAL_PAGE_LINES;
            unsigned long line = 0;
            for (unsigned long i = 0; i < journal_len; i++) {
                if (line >= first_line && line < last_line) {
                    sz_buf_putc(body, journal_buf[i]);
                }
                if (journal_buf[i] == '\n') {
                    line++;
                    if (line >= last_line) {
                        break;
                    }
                }
            }
            return 0;
        }
        if (journal_len == 0) {
            sz_buf_puts(body, "journal empty\n");
        } else {
            sz_buf_puts(body, journal_buf);
        }
        return 0;
    }
    if (sz_strcmp(cmd, "status") == 0) {
        struct sz_service *s = find_service(req->arg);
        if (s == 0) {
            sz_buf_puts(body, "service not found: ");
            sz_buf_puts(body, req->arg);
            sz_buf_putc(body, '\n');
            return 1;
        }
        status_body(body, s);
        return 0;
    }
    if (sz_strcmp(cmd, "start") == 0) {
        struct sz_service *s = find_service(req->arg);
        if (s == 0) {
            sz_buf_puts(body, "service not found: ");
            sz_buf_puts(body, req->arg);
            sz_buf_putc(body, '\n');
            return 1;
        }
        op_error[0] = '\0';
        if (start_service_depth(s, 0) != 0) {
            sz_buf_puts(body, "start failed: ");
            sz_buf_puts(body, op_error[0] ? op_error : s->error);
            sz_buf_putc(body, '\n');
            return 1;
        }
        sz_buf_puts(body, "started ");
        sz_buf_puts(body, s->id);
        sz_buf_putc(body, '\n');
        return 0;
    }
    if (sz_strcmp(cmd, "stop") == 0) {
        struct sz_service *s = find_service(req->arg);
        if (s == 0) {
            sz_buf_puts(body, "service not found: ");
            sz_buf_puts(body, req->arg);
            sz_buf_putc(body, '\n');
            return 1;
        }
        if (stop_service(s) != 0) {
            sz_buf_puts(body, "stop failed: ");
            sz_buf_puts(body, op_error[0] ? op_error : s->error);
            sz_buf_putc(body, '\n');
            return 1;
        }
        sz_buf_puts(body, "stopped ");
        sz_buf_puts(body, s->id);
        sz_buf_putc(body, '\n');
        return 0;
    }
    if (sz_strcmp(cmd, "restart") == 0) {
        struct sz_service *s = find_service(req->arg);
        if (s == 0) {
            sz_buf_puts(body, "service not found: ");
            sz_buf_puts(body, req->arg);
            sz_buf_putc(body, '\n');
            return 1;
        }
        if (stop_service(s) != 0 || start_service_depth(s, 0) != 0) {
            sz_buf_puts(body, "restart failed: ");
            sz_buf_puts(body, op_error[0] ? op_error : s->error);
            sz_buf_putc(body, '\n');
            return 1;
        }
        sz_buf_puts(body, "restarted ");
        sz_buf_puts(body, s->id);
        sz_buf_putc(body, '\n');
        return 0;
    }
    if (sz_strcmp(cmd, "enable") == 0 || sz_strcmp(cmd, "disable") == 0) {
        int enable = (sz_strcmp(cmd, "enable") == 0);
        struct sz_service *s = find_service(req->arg);
        if (s == 0) {
            sz_buf_puts(body, "service not found: ");
            sz_buf_puts(body, req->arg);
            sz_buf_putc(body, '\n');
            return 1;
        }
        if (s->config_error) {
            sz_buf_puts(body, "invalid config: ");
            sz_buf_puts(body, s->id);
            sz_buf_putc(body, '\n');
            return 1;
        }
        s->enabled = enable;
        int prc = persist_enabled(s, enable);
        sz_buf_puts(body, enable ? "enabled " : "disabled ");
        sz_buf_puts(body, s->id);
        if (prc != 0) {
            sz_buf_puts(body, " (in-memory only; persistent store unavailable)");
        }
        sz_buf_putc(body, '\n');
        syslog_service_event(s, enable ? "enabled" : "disabled");
        return 0;
    }
    sz_buf_puts(body, "unknown request\n");
    return 2;
}

static int command_is_privileged(const char *cmd)
{
    return sz_strcmp(cmd, "start") == 0 ||
           sz_strcmp(cmd, "stop") == 0 ||
           sz_strcmp(cmd, "restart") == 0 ||
           sz_strcmp(cmd, "enable") == 0 ||
           sz_strcmp(cmd, "disable") == 0 ||
           sz_strcmp(cmd, "recover") == 0 ||
           sz_strcmp(cmd, "reboot") == 0 ||
           sz_strcmp(cmd, "poweroff") == 0;
}

static void response_path_for(const char *req_name, char *out,
                              unsigned long cap)
{
    unsigned long len = sz_strlen(req_name);
    struct sz_buf b;
    sz_buf_init(&b, out, cap);
    sz_buf_puts(&b, SZ_IPC_DIR "/");
    if (len > 4) {
        for (unsigned long i = 0; i < len - 4; i++) {
            sz_buf_putc(&b, req_name[i]);
        }
    }
    sz_buf_puts(&b, ".res");
}

static void write_response(const char *req_name, const char *token, int rc,
                           const char *body)
{
    char path[ZEROS_PATH_MAX];
    response_path_for(req_name, path, sizeof(path));
    char resp[2048];
    struct sz_buf b;
    sz_buf_init(&b, resp, sizeof(resp));
    sz_buf_puts(&b, "SZ1\ntoken ");
    sz_buf_puts(&b, (token != 0 && token[0]) ? token : "0");
    sz_buf_puts(&b, "\nrc ");
    sz_buf_put_long(&b, rc);
    sz_buf_putc(&b, '\n');
    if (body != 0) {
        sz_buf_puts(&b, body);
    }
    int fd = open(path, ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
    if (fd >= 0) {
        long off = 0;
        while (off < (long)b.len) {
            long w = write(fd, resp + off, b.len - (unsigned long)off);
            if (w <= 0) {
                break;
            }
            off += w;
        }
        close(fd);
    }
}

static int request_pid_from_name(const char *req_name, unsigned long *pid_out)
{
    unsigned long len = sz_strlen(req_name);
    if (!sz_ends_with(req_name, ".req") || len <= 4) {
        return -1;
    }
    unsigned long stem = len - 4;
    if (stem > 8) {
        return -1;
    }
    unsigned long pid = 0;
    for (unsigned long i = 0; i < stem; i++) {
        char c = req_name[i];
        if (c < '0' || c > '9') {
            return -1;
        }
        pid = pid * 10UL + (unsigned long)(c - '0');
    }
    if (pid <= 1 || pid > 0x7FFFFFFFUL) {
        return -1;
    }
    *pid_out = pid;
    return 0;
}

static int request_owner_matches(const char *req_name, const char *token)
{
    unsigned long pid = 0;
    if (request_pid_from_name(req_name, &pid) != 0) {
        return 0;
    }
    unsigned long stem = sz_strlen(req_name) - 4;
    unsigned long i = 0;
    if (token[0] == '\0') {
        return 0;
    }
    while (i < stem) {
        if (token[i] != req_name[i]) {
            return 0;
        }
        i++;
    }
    return token[i] == '-';
}

static void process_request_file(const char *req_path, const char *req_name)
{
    struct zeros_stat st;
    if (stat(req_path, &st) != 0) {
        (void)unlink(req_path);
        return;
    }
    int fd = open(req_path, ZO_RDONLY);
    if (fd < 0) {
        (void)unlink(req_path);
        return;
    }
    char data[1024];
    long n = read(fd, data, sizeof(data) - 1);
    close(fd);
    if (n < 0) {
        (void)unlink(req_path);
        return;
    }
    if (n == 0) {
        write_response(req_name, "0", 2, "invalid request\n");
        (void)unlink(req_path);
        return;
    }
    data[n] = '\0';
    struct sz_request req;
    if (sz_parse_request(data, &req) != 0) {
        write_response(req_name, "0", 2, "invalid request\n");
        (void)unlink(req_path);
        return;
    }
    unsigned long file_pid = 0;
    if (request_pid_from_name(req_name, &file_pid) != 0 ||
        st.owner_pid != (unsigned int)file_pid ||
        !request_owner_matches(req_name, req.token)) {
        write_response(req_name, req.token, 1, "unauthorized request\n");
        (void)unlink(req_path);
        return;
    }
    unsigned int requester_uid = st.owner_uid;
    if (command_is_privileged(req.cmd) && requester_uid != 0) {
        write_response(req_name, req.token, 1,
                       "unauthorized request: permission denied (root required)\n");
        (void)unlink(req_path);
        return;
    }
    if (sz_strcmp(req.cmd, "reboot") == 0 ||
        sz_strcmp(req.cmd, "poweroff") == 0) {
        int is_reboot = sz_strcmp(req.cmd, "reboot") == 0;
        write_response(req_name, req.token, 0,
                       is_reboot ? "rebooting\n" : "powering off\n");
        (void)unlink(req_path);
        syslog_line(is_reboot ? "reboot requested" : "poweroff requested");
        console_line("[systemz] ", is_reboot ? "reboot requested" : "poweroff requested", 0);
        sleep_ms(60);
        if (is_reboot) {
            reboot_system();
        } else {
            poweroff_system();
        }
        return;
    }
    char body_buf[1536];
    struct sz_buf body;
    sz_buf_init(&body, body_buf, sizeof(body_buf));
    int rc = handle_request(&req, &body);
    write_response(req_name, req.token, rc, body.data);
    (void)unlink(req_path);
}

#define SZ_IPC_BATCH 16

static void process_ipc_requests(void)
{
    for (;;) {
        char names[SZ_IPC_BATCH][ZEROS_NAME_MAX];
        int count = 0;
        int fd = open(SZ_IPC_DIR, ZO_RDONLY);
        if (fd < 0) {
            return;
        }
        struct zeros_dirent entries[8];
        for (;;) {
            long n = getdents(fd, entries, sizeof(entries));
            if (n <= 0) {
                break;
            }
            unsigned long got = (unsigned long)n / sizeof(entries[0]);
            for (unsigned long i = 0; i < got; i++) {
                if (!sz_ends_with(entries[i].name, ".req")) {
                    continue;
                }
                if (count < SZ_IPC_BATCH) {
                    sz_strcpy(names[count], entries[i].name, ZEROS_NAME_MAX);
                    count++;
                }
            }
        }
        close(fd);
        if (count == 0) {
            return;
        }
        for (int i = 0; i < count; i++) {
            char path[ZEROS_PATH_MAX];
            struct sz_buf b;
            sz_buf_init(&b, path, sizeof(path));
            sz_buf_puts(&b, SZ_IPC_DIR "/");
            sz_buf_puts(&b, names[i]);
            process_request_file(path, names[i]);
        }
    }
}

static struct sz_stale_entry *stale_find(const char *path)
{
    for (int i = 0; i < SZ_STALE_MAX; i++) {
        if (stale_entries[i].used &&
            sz_strcmp(stale_entries[i].path, path) == 0) {
            return &stale_entries[i];
        }
    }
    return 0;
}

static struct sz_stale_entry *stale_alloc(void)
{
    for (int i = 0; i < SZ_STALE_MAX; i++) {
        if (!stale_entries[i].used) {
            memset(&stale_entries[i], 0, sizeof(stale_entries[i]));
            return &stale_entries[i];
        }
    }
    int oldest = 0;
    for (int i = 1; i < SZ_STALE_MAX; i++) {
        if (stale_entries[i].first_seen < stale_entries[oldest].first_seen) {
            oldest = i;
        }
    }
    memset(&stale_entries[oldest], 0, sizeof(stale_entries[oldest]));
    return &stale_entries[oldest];
}

static int stale_name_relevant(const char *name, int is_ipc)
{
    if (is_ipc) {
        return sz_ends_with(name, ".req") || sz_ends_with(name, ".res");
    }
    return sz_ends_with(name, ".ready");
}

static void scan_stale_dir(const char *dir, int is_ipc, unsigned long now)
{
    char names[SZ_STALE_MAX][ZEROS_NAME_MAX];
    int count = 0;
    int fd = open(dir, ZO_RDONLY);
    if (fd < 0) {
        return;
    }
    struct zeros_dirent entries[8];
    for (;;) {
        long n = getdents(fd, entries, sizeof(entries));
        if (n <= 0) {
            break;
        }
        unsigned long got = (unsigned long)n / sizeof(entries[0]);
        for (unsigned long i = 0; i < got; i++) {
            if (!stale_name_relevant(entries[i].name, is_ipc)) {
                continue;
            }
            if (count < SZ_STALE_MAX) {
                sz_strcpy(names[count], entries[i].name, ZEROS_NAME_MAX);
                count++;
            }
        }
    }
    close(fd);
    for (int i = 0; i < count; i++) {
        char path[ZEROS_PATH_MAX];
        struct sz_buf b;
        sz_buf_init(&b, path, sizeof(path));
        sz_buf_puts(&b, dir);
        sz_buf_putc(&b, '/');
        sz_buf_puts(&b, names[i]);
        struct sz_stale_entry *e = stale_find(path);
        if (e == 0) {
            e = stale_alloc();
            if (e == 0) {
                continue;
            }
            sz_strcpy(e->path, path, sizeof(e->path));
            e->first_seen = now;
            e->used = 1;
        }
        e->generation = stale_generation;
        struct zeros_stat st;
        if (stat(path, &st) != 0) {
            e->used = 0;
            continue;
        }
        unsigned long age = (now >= e->first_seen) ? now - e->first_seen : 0;
        int orphan = (st.owner_pid > 0 && kill((int)st.owner_pid, 0) != 0);
        if (age >= SZ_STALE_TTL_MS ||
            (orphan && age >= SZ_STALE_ORPHAN_GRACE_MS)) {
            if (unlink(path) == 0) {
                e->used = 0;
            }
        }
    }
}

static void cleanup_stale_files(void)
{
    unsigned long now = now_ms();
    if (last_stale_scan != 0 &&
        now - last_stale_scan < SZ_STALE_SCAN_MS) {
        return;
    }
    last_stale_scan = now;
    stale_generation++;
    if (stale_generation == 0) {
        stale_generation = 1;
    }
    scan_stale_dir(SZ_IPC_DIR, 1, now);
    scan_stale_dir(SZ_NOTIFY_DIR, 0, now);
    for (int i = 0; i < SZ_STALE_MAX; i++) {
        if (stale_entries[i].used &&
            stale_entries[i].generation != stale_generation) {
            stale_entries[i].used = 0;
        }
    }
}

static int boot_visited[SZ_MAX_SERVICES];
static int boot_order[SZ_MAX_SERVICES];
static int boot_order_count;

static int dep_is_required(const struct sz_service *s, const char *name)
{
    for (int i = 0; i < s->n_requires; i++) {
        if (sz_strcmp(s->requires[i], name) == 0) return 1;
    }
    for (int i = 0; i < s->n_wants; i++) {
        if (sz_strcmp(s->wants[i], name) == 0) return 1;
    }
    return 0;
}

static void boot_visit(int index)
{
    if (boot_visited[index]) {
        return;
    }
    boot_visited[index] = 1;
    struct sz_service *s = &services[index];
    for (int j = 0; j < service_count; j++) {
        if (j == index) {
            continue;
        }
        if (service_has_dep(s, services[j].id)) {
            if (services[j].enabled || dep_is_required(s, services[j].id)) {
                boot_visit(j);
            }
        }
    }
    boot_order[boot_order_count++] = index;
}

static void boot_services(void)
{
    memset(boot_visited, 0, sizeof(boot_visited));
    boot_order_count = 0;
    for (int i = 0; i < service_count; i++) {
        if (services[i].enabled && !services[i].config_error) {
            boot_visit(i);
        }
    }
    for (int k = 0; k < boot_order_count; k++) {
        struct sz_service *s = &services[boot_order[k]];
        if (s->config_error) {
            console_line("[systemz] boot skip ", s->id, " (invalid config)");
            continue;
        }
        if (s->state == SZ_RUNNING) {
            continue;
        }
        console_line("[systemz] boot start ", s->id, 0);
        op_error[0] = '\0';
        if (start_service_depth(s, 0) != 0) {
            console_line("[systemz] boot failed ", s->id,
                         op_error[0] ? op_error : "start error");
            syslog_service_event(s, "boot start failed");
        } else {
            syslog_service_event(s, "boot started");
        }
    }
}

static void write_pid_file(void)
{
    int fd = open(SZ_RUN_DIR "/systemz.pid", ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
    if (fd >= 0) {
        const char *pid = "1\n";
        (void)write(fd, pid, 2);
        close(fd);
    }
}

int main(void)
{
    syslog_line("systemz-init " SZ_VERSION " starting as pid 1");
    console_line("[systemz] SystemZ " SZ_VERSION " init starting", 0, 0);
    write_pid_file();
    int mrc = mount(0, 3, SZ_PERSIST_DIR);
    if (mrc == 0) {
        persist_available = 1;
        journal_load();
        journal_append_msg("boot " SZ_VERSION " as pid 1");
        syslog_line("persistent storage mounted at " SZ_PERSIST_DIR);
        console_line("[systemz] persistent storage ready", 0, 0);
    } else {
        persist_available = 0;
        syslog_line("persistent storage unavailable; continuing without it");
        console_line("[systemz] persistent storage unavailable", 0, 0);
    }
    int cmdline_recovery = cmdline_requests_recovery();
    if (cmdline_recovery) {
        recovery_mode = 1;
        syslog_line("recovery requested via cmdline; services not auto-started");
        console_line("[systemz] ", "recovery requested via cmdline", 0);
    }
    load_services();
    validate_dependency_graph();
    if (!recovery_mode) {
        boot_services();
        syslog_line("boot manager complete");
        console_line("[systemz] boot complete", 0, 0);
    } else {
        syslog_line("recovery mode active; services not auto-started");
        console_line("[systemz] recovery mode active", 0, 0);
        schedule_recovery_shell(200);
    }
    for (;;) {
        supervisor_tick();
        process_ipc_requests();
        cleanup_stale_files();
        sleep_ms(20);
    }
    return 0;
}
