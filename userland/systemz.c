#include "systemz-core.h"

static int write_all(int fd, const char *buf, unsigned long len)
{
    unsigned long off = 0;
    while (off < len) {
        long w = write(fd, buf + off, len - off);
        if (w <= 0) {
            return -1;
        }
        off += (unsigned long)w;
    }
    return 0;
}

static void usage(void)
{
    puts("usage: systemz <command> [service]\n");
    puts("  start|stop|restart|status|enable|disable <service>\n");
    puts("  list\n  version\n  journal [PAGE]\n  recover\n  reboot\n  poweroff\n");
}

static int command_needs_arg(const char *cmd)
{
    return sz_strcmp(cmd, "start") == 0 || sz_strcmp(cmd, "stop") == 0 ||
           sz_strcmp(cmd, "restart") == 0 ||
           sz_strcmp(cmd, "status") == 0 ||
           sz_strcmp(cmd, "enable") == 0 ||
           sz_strcmp(cmd, "disable") == 0;
}

static int command_valid(const char *cmd)
{
    return command_needs_arg(cmd) || sz_strcmp(cmd, "list") == 0 ||
           sz_strcmp(cmd, "version") == 0 ||
           sz_strcmp(cmd, "journal") == 0 ||
           sz_strcmp(cmd, "recover") == 0 ||
           sz_strcmp(cmd, "reboot") == 0 || sz_strcmp(cmd, "poweroff") == 0;
}

static int parse_response(const char *text, const char *token, int *rc_out,
                          const char **body_out)
{
    if (!sz_starts_with(text, "SZ1\n")) {
        return -1;
    }
    const char *p = text + 4;
    if (!sz_starts_with(p, "token ")) {
        return -1;
    }
    p += 6;
    const char *tok_start = p;
    while (*p != '\0' && *p != '\n') {
        p++;
    }
    unsigned long tok_len = (unsigned long)(p - tok_start);
    if (tok_len != sz_strlen(token) ||
        sz_strncmp(tok_start, token, tok_len) != 0) {
        return -1;
    }
    if (*p == '\n') {
        p++;
    }
    if (!sz_starts_with(p, "rc ")) {
        return -1;
    }
    p += 3;
    int rc = 0;
    int neg = 0;
    if (*p == '-') {
        neg = 1;
        p++;
    }
    int digits = 0;
    while (*p >= '0' && *p <= '9') {
        rc = rc * 10 + (*p - '0');
        p++;
        digits++;
    }
    if (digits == 0) {
        return -1;
    }
    if (neg) {
        rc = -rc;
    }
    if (*p == '\n') {
        p++;
    } else if (*p != '\0') {
        return -1;
    }
    *rc_out = rc;
    *body_out = p;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 2;
    }
    const char *cmd = argv[1];
    if (sz_strcmp(cmd, "--version") == 0 || sz_strcmp(cmd, "version") == 0) {
        if (argc > 2) {
            puts("systemz: unexpected argument\n");
            return 2;
        }
        puts("SystemZ " SZ_VERSION "\n");
        return 0;
    }
    if (!command_valid(cmd)) {
        puts("systemz: unknown command: ");
        puts(cmd);
        putchar('\n');
        usage();
        return 2;
    }
    if (sz_strcmp(cmd, "journal") == 0) {
        if (argc > 3) {
            puts("systemz: unexpected argument\n");
            return 2;
        }
        if (argc == 3) {
            unsigned long page = 0;
            if (sz_parse_uint(argv[2], 999999UL, &page) != 0 || page == 0) {
                puts("systemz: invalid journal page\n");
                return 2;
            }
        }
    } else if (command_needs_arg(cmd)) {
        if (argc < 3) {
            puts("systemz: missing service name\n");
            return 2;
        }
        if (!sz_valid_service_name(argv[2])) {
            puts("systemz: invalid service name\n");
            return 2;
        }
    } else if (argc > 2) {
        puts("systemz: unexpected argument\n");
        return 2;
    }

    struct sz_request req;
    memset(&req, 0, sizeof(req));
    int pid = getpid();
    unsigned long t = ticks();
    struct sz_buf tb;
    sz_buf_init(&tb, req.token, sizeof(req.token));
    sz_buf_put_long(&tb, pid);
    sz_buf_putc(&tb, '-');
    sz_buf_put_ulong(&tb, t);
    sz_strcpy(req.cmd, cmd, sizeof(req.cmd));
    if (argc >= 3) {
        if (sz_strcmp(cmd, "journal") == 0) {
            sz_strcpy(req.arg, argv[2], sizeof(req.arg));
        } else {
            sz_normalize_service_name(argv[2], req.arg, sizeof(req.arg));
        }
    }
    char req_text[256];
    if (sz_make_request(req_text, sizeof(req_text), &req) != 0) {
        puts("systemz: request too large\n");
        return 2;
    }
    char req_path[ZEROS_PATH_MAX];
    char res_path[ZEROS_PATH_MAX];
    struct sz_buf pb;
    sz_buf_init(&pb, req_path, sizeof(req_path));
    sz_buf_puts(&pb, SZ_IPC_DIR "/");
    sz_buf_put_long(&pb, pid);
    sz_buf_puts(&pb, ".req");
    sz_buf_init(&pb, res_path, sizeof(res_path));
    sz_buf_puts(&pb, SZ_IPC_DIR "/");
    sz_buf_put_long(&pb, pid);
    sz_buf_puts(&pb, ".res");

    /* Clear any stale response left by an earlier process with this PID. */
    int clearfd = open(res_path, ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
    if (clearfd >= 0) {
        close(clearfd);
    }
    int fd = open(req_path, ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
    if (fd < 0) {
        (void)unlink(res_path);
        puts("systemz: cannot create IPC request\n");
        return 1;
    }
    if (write_all(fd, req_text, sz_strlen(req_text)) != 0) {
        close(fd);
        (void)unlink(req_path);
        puts("systemz: cannot write IPC request\n");
        return 1;
    }
    close(fd);

    unsigned long deadline = ticks() + 300;
    int rc = 1;
    const char *body = 0;
    char resp[2048];
    int got = 0;
    while (ticks() < deadline) {
        sleep_ms(10);
        int rfd = open(res_path, ZO_RDONLY);
        if (rfd < 0) {
            continue;
        }
        long n = read(rfd, resp, sizeof(resp) - 1);
        close(rfd);
        if (n <= 0) {
            continue;
        }
        resp[n] = '\0';
        int parsed_rc = 0;
        const char *parsed_body = 0;
        if (parse_response(resp, req.token, &parsed_rc, &parsed_body) == 0) {
            rc = parsed_rc;
            body = parsed_body;
            got = 1;
            (void)unlink(res_path);
            break;
        }
    }
    if (!got) {
        (void)unlink(req_path);
        puts("systemz: request timed out (is systemz-init running?)\n");
        return 1;
    }
    struct sz_buf out;
    char outbuf[1600];
    sz_buf_init(&out, outbuf, sizeof(outbuf));
    sz_buf_puts(&out, body);
    int outfd = rc == 0 ? 1 : 2;
    (void)write_all(outfd, out.data, out.len);
    return rc == 0 ? 0 : 1;
}
