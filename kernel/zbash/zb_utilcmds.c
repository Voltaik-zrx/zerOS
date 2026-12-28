#include <zerox/zbash.h>
#include "zb_internal.h"
#include <zerox/console.h>
#include <zerox/kheap.h>
#include <zerox/string.h>
#include <zerox/vfs.h>

/* ------------------------------------------------------------------ */
/* helpers                                                            */
/* ------------------------------------------------------------------ */

static void out_u64(uint64_t v, unsigned base, int upper)
{
    struct zb_buf b;
    zb_buf_init(&b);
    zb_buf_put_u64(&b, v, base, upper);
    console_puts(zb_buf_cstr(&b));
    zb_buf_free(&b);
}

static void print_escaped_char(char c)
{
    if (c == '\n') {
        console_puts("\\n");
    } else if (c == '\t') {
        console_puts("\\t");
    } else if (c == '\\') {
        console_puts("\\\\");
    } else {
        console_putc(c);
    }
}

int u_basename_dirname(int argc, char **argv, int want_dirname)
{
    if (argc != 2) {
        console_puterrs(want_dirname ? "dirname: expected one path\n"
                                    : "basename: expected one path\n");
        return 1;
    }
    const char *path = argv[1];
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/') len--;
    if (!want_dirname) {
        size_t start = len;
        while (start > 0 && path[start - 1] != '/') start--;
        if (len == 1 && path[0] == '/') start = 0;
        for (size_t i = start; i < len; i++) console_putc(path[i]);
        console_putc('\n');
        return 0;
    }
    if (len == 0) {
        console_puts(".\n");
        return 0;
    }
    size_t end = len;
    while (end > 0 && path[end - 1] != '/') end--;
    if (end == 0) {
        console_puts(".\n");
    } else if (end == 1) {
        console_puts("/\n");
    } else {
        for (size_t i = 0; i + 1 < end; i++) console_putc(path[i]);
        console_putc('\n');
    }
    return 0;
}

int u_seq(int argc, char **argv)
{
    if (argc < 2 || argc > 4) {
        console_puterrs("seq: usage: seq [start [step]] end\n");
        return 1;
    }
    int64_t start = 1, step = 1, end;
    if (argc == 2) {
        if (!zb_parse_int(argv[1], &end)) goto invalid;
    } else if (argc == 3) {
        if (!zb_parse_int(argv[1], &start) || !zb_parse_int(argv[2], &end))
            goto invalid;
    } else if (!zb_parse_int(argv[1], &start) ||
               !zb_parse_int(argv[2], &step) || !zb_parse_int(argv[3], &end)) {
        goto invalid;
    }
    if (step == 0) goto invalid;
    int emitted = 0;
    int64_t value = start;
    const int64_t max_value = (int64_t)(~(uint64_t)0 >> 1);
    const int64_t min_value = -max_value - 1;
    while ((step > 0 && value <= end) || (step < 0 && value >= end)) {
        if (emitted >= 100000) {
            console_puterrs("seq: output limit exceeded\n");
            return 1;
        }
        struct zb_buf text;
        zb_buf_init(&text);
        zb_buf_put_i64(&text, value);
        console_puts(zb_buf_cstr(&text));
        zb_buf_free(&text);
        console_putc('\n');
        emitted++;
        if ((step > 0 && value > max_value - step) ||
            (step < 0 && value < min_value - step)) break;
        value += step;
    }
    return 0;
invalid:
    console_puterrs("seq: invalid numeric argument\n");
    return 1;
}

/* Locate the effective input for a stream command: either a RAM file given
 * as an argument, or the inherited pipeline input. */
struct stream {
    const char *data;
    size_t len;
    int from_file;
    char *owned;
};

static void stream_release(struct stream *st)
{
    if (st->owned != NULL) {
        kfree(st->owned);
        st->owned = NULL;
    }
}

static int stream_from_arg(struct zbash *sh, const char *name, struct stream *st)
{
    char *data = NULL;
    size_t len = 0;
    int is_dir = 0;
    int rc = zb_input_read(sh, name, &data, &len, &is_dir);
    if (rc != 0) {
        console_puterrs("zbash: ");
        console_puterrs(name);
        if (rc == -2) {
            console_puterrs(": Is a directory\n");
        } else if (rc == -3) {
            console_puterrs(": out of memory\n");
        } else {
            console_puterrs(": No such file or directory\n");
        }
        return -1;
    }
    st->data = data;
    st->len = len;
    st->from_file = 1;
    st->owned = data;
    return 0;
}

static int stream_stdin(struct zb_ctx *ctx, struct stream *st)
{
    st->owned = NULL;
    if (ctx == NULL || ctx->in == NULL || ctx->in_pos >= ctx->in_len) {
        st->data = "";
        st->len = 0;
        st->from_file = 0;
        return 0;
    }
    st->data = ctx->in + ctx->in_pos;
    st->len = ctx->in_len - ctx->in_pos;
    st->from_file = 0;
    return 0;
}

/* ------------------------------------------------------------------ */
/* cat                                                                */
/* ------------------------------------------------------------------ */

static int u_cat(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    int numbered = argc > 1 && strcmp(argv[1], "-n") == 0;
    int first = numbered ? 2 : 1;
    uint64_t line = 1;
    int line_start = 1;
    if (first == argc) {
        struct stream st;
        stream_stdin(ctx, &st);
        for (size_t i = 0; i < st.len; i++) {
            if (numbered && line_start) {
                uint64_t n = line++;
                int digits = 1;
                for (uint64_t x = n; x >= 10; x /= 10) digits++;
                while (digits++ < 6) console_putc(' ');
                out_u64(n, 10, 0);
                console_putc('\t');
            }
            console_putc(st.data[i]);
            line_start = st.data[i] == '\n';
        }
        if (ctx != NULL) {
            ctx->in_pos = ctx->in_len;
        }
        stream_release(&st);
        return 0;
    }
    int status = 0;
    for (int i = first; i < argc; i++) {
        struct stream st;
        if (stream_from_arg(sh, argv[i], &st) != 0) {
            status = 1;
            continue;
        }
        for (size_t j = 0; j < st.len; j++) {
            if (numbered && line_start) {
                uint64_t n = line++;
                int digits = 1;
                for (uint64_t x = n; x >= 10; x /= 10) digits++;
                while (digits++ < 6) console_putc(' ');
                out_u64(n, 10, 0);
                console_putc('\t');
            }
            console_putc(st.data[j]);
            line_start = st.data[j] == '\n';
        }
        stream_release(&st);
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* tee                                                                */
/* ------------------------------------------------------------------ */

static int u_tee(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    int append = 0;
    int first_file = 1;
    if (first_file < argc && strcmp(argv[first_file], "-a") == 0) {
        append = 1;
        first_file++;
    }
    if (first_file < argc && argv[first_file][0] == '-') {
        console_puterrs("zbash: tee: unsupported option: ");
        console_puterrs(argv[first_file]);
        console_puterrc('\n');
        return 1;
    }

    struct zb_ramfile *files[16];
    int nfiles = 0;
    int status = 0;
    for (int i = first_file; i < argc; i++) {
        if (nfiles >= (int)ARRAY_SIZE(files)) {
            console_puterrs("zbash: tee: too many output files\n");
            status = 1;
            break;
        }
        struct zb_ramfile *file = NULL;
        int rc = zb_file_open(sh, argv[i], !append, &file);
        if (rc != ZB_FS_OK || file == NULL) {
            console_puterrs("zbash: tee: cannot open '");
            console_puterrs(argv[i]);
            console_puterrs("' for writing\n");
            status = 1;
            continue;
        }
        files[nfiles++] = file;
    }

    struct stream input;
    stream_stdin(ctx, &input);
    for (size_t i = 0; i < input.len; i++) {
        char c = input.data[i];
        console_putc(c);
        for (int f = 0; f < nfiles; f++) {
            if (zb_file_putc(files[f], c) != 0) status = 1;
        }
    }
    if (ctx != NULL) ctx->in_pos = ctx->in_len;
    return status;
}

/* ------------------------------------------------------------------ */
/* wc                                                                 */
/* ------------------------------------------------------------------ */

struct wc_counts {
    uint64_t lines;
    uint64_t words;
    uint64_t bytes;
};

static void wc_count(const char *data, size_t len, struct wc_counts *c)
{
    int in_word = 0;
    for (size_t i = 0; i < len; i++) {
        char ch = data[i];
        c->bytes++;
        if (ch == '\n') {
            c->lines++;
        }
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
            in_word = 0;
        } else if (!in_word) {
            in_word = 1;
            c->words++;
        }
    }
}

static void wc_print_field(int show, uint64_t v, int *first)
{
    if (!show) {
        return;
    }
    if (!*first) {
        console_putc(' ');
    }
    *first = 0;
    out_u64(v, 10, 0);
}

static int u_wc(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    int show_l = 0, show_w = 0, show_c = 0;
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        for (size_t j = 1; argv[i][j] != '\0'; j++) {
            if (argv[i][j] == 'l') show_l = 1;
            else if (argv[i][j] == 'w') show_w = 1;
            else if (argv[i][j] == 'c') show_c = 1;
            else if (argv[i][j] == 'm') show_c = 1;
            else {
                console_puterrs("zbash: wc: unsupported option: -");
                console_puterrc(argv[i][j]);
                console_puterrc('\n');
                return 1;
            }
        }
        i++;
    }
    if (!show_l && !show_w && !show_c) {
        show_l = show_w = show_c = 1;
    }

    int status = 0;
    int nfiles = argc - i;
    struct wc_counts total;
    total.lines = total.words = total.bytes = 0;

    if (nfiles == 0) {
        struct stream st;
        stream_stdin(ctx, &st);
        struct wc_counts c;
        c.lines = c.words = c.bytes = 0;
        wc_count(st.data, st.len, &c);
        int first = 1;
        wc_print_field(show_l, c.lines, &first);
        wc_print_field(show_w, c.words, &first);
        wc_print_field(show_c, c.bytes, &first);
        console_putc('\n');
        if (ctx != NULL) {
            ctx->in_pos = ctx->in_len;
        }
        stream_release(&st);
        return 0;
    }

    for (; i < argc; i++) {
        struct stream st;
        if (stream_from_arg(sh, argv[i], &st) != 0) {
            status = 1;
            continue;
        }
        struct wc_counts c;
        c.lines = c.words = c.bytes = 0;
        wc_count(st.data, st.len, &c);
        stream_release(&st);
        total.lines += c.lines;
        total.words += c.words;
        total.bytes += c.bytes;
        int first = 1;
        wc_print_field(show_l, c.lines, &first);
        wc_print_field(show_w, c.words, &first);
        wc_print_field(show_c, c.bytes, &first);
        console_putc(' ');
        console_puts(argv[i]);
        console_putc('\n');
    }
    if (nfiles > 1) {
        int first = 1;
        wc_print_field(show_l, total.lines, &first);
        wc_print_field(show_w, total.words, &first);
        wc_print_field(show_c, total.bytes, &first);
        console_puts(" total\n");
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* tr                                                                 */
/* ------------------------------------------------------------------ */

static int tr_expand_set(const char *s, char *out, int max)
{
    int n = 0;
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] == '\\' && s[i + 1] != '\0') {
            i++;
            char c = s[i];
            if (c == 'n') c = '\n';
            else if (c == 't') c = '\t';
            else if (c == 'r') c = '\r';
            else if (c == '\\') c = '\\';
            if (n < max) out[n++] = c;
            continue;
        }
        if (s[i + 1] == '-' && s[i + 2] != '\0' && s[i] <= s[i + 2]) {
            char a = s[i];
            char b = s[i + 2];
            for (char c = a; c <= b && n < max; c++) {
                out[n++] = c;
            }
            i += 2;
            continue;
        }
        if (n < max) {
            out[n++] = s[i];
        }
    }
    return n;
}

static int u_tr(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    (void)sh;
    int del = 0;
    int i = 1;
    if (i < argc && strcmp(argv[i], "-d") == 0) {
        del = 1;
        i++;
    }
    if (i >= argc || (!del && i + 1 >= argc)) {
        console_puterrs("zbash: tr: usage: tr [-d] set1 [set2]\n");
        return 1;
    }
    char set1[256];
    char set2[256];
    int n1 = tr_expand_set(argv[i], set1, (int)sizeof(set1));
    int n2 = 0;
    if (!del) {
        n2 = tr_expand_set(argv[i + 1], set2, (int)sizeof(set2));
        if (n2 == 0) {
            return 1;
        }
    }

    struct stream st;
    stream_stdin(ctx, &st);

    for (size_t k = 0; k < st.len; k++) {
        char c = st.data[k];
        int idx = -1;
        for (int j = 0; j < n1; j++) {
            if (set1[j] == c) {
                idx = j;
                break;
            }
        }
        if (idx >= 0) {
            if (del) {
                continue;
            }
            if (idx >= n2) {
                idx = n2 - 1;
            }
            console_putc(set2[idx]);
        } else {
            console_putc(c);
        }
    }
    if (ctx != NULL) {
        ctx->in_pos = ctx->in_len;
    }
    stream_release(&st);
    return 0;
}

/* ------------------------------------------------------------------ */
/* grep                                                               */
/* ------------------------------------------------------------------ */

static char lower_char(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

static int match_at(const char *line, const char *pat, int ignore_case)
{
    size_t plen = strlen(pat);
    if (ignore_case) {
        size_t llen = strlen(line);
        if (plen == 0) return 1;
        for (size_t i = 0; i + plen <= llen; i++) {
            size_t j = 0;
            while (j < plen && lower_char(line[i + j]) == lower_char(pat[j])) j++;
            if (j == plen) return 1;
        }
        return 0;
    }
    if (plen == 0) return 1;
    size_t llen = strlen(line);
    for (size_t i = 0; i + plen <= llen; i++) {
        size_t j = 0;
        while (j < plen && line[i + j] == pat[j]) j++;
        if (j == plen) return 1;
    }
    return 0;
}

static int line_matches(const char *line, size_t llen, const char *pat,
                        int ignore_case)
{
    int anchor_start = 0;
    int anchor_end = 0;
    if (pat[0] == '^') {
        anchor_start = 1;
        pat++;
    }
    size_t plen = strlen(pat);
    if (plen > 0 && pat[plen - 1] == '$') {
        anchor_end = 1;
        plen--;
    }
    char *tmp_pat = zb_strndup(pat, plen);
    if (tmp_pat == NULL) return 0;
    char *tmp_line = zb_strndup(line, llen);
    if (tmp_line == NULL) {
        kfree(tmp_pat);
        return 0;
    }
    int res;
    if (anchor_start && anchor_end) {
        res = (strlen(tmp_line) == plen);
        if (res && ignore_case) {
            for (size_t i = 0; i < plen; i++) {
                if (lower_char(tmp_line[i]) != lower_char(tmp_pat[i])) {
                    res = 0;
                    break;
                }
            }
        } else if (res) {
            res = (strcmp(tmp_line, tmp_pat) == 0);
        }
    } else if (anchor_start) {
        if (strlen(tmp_line) < plen) {
            res = 0;
        } else {
            res = 1;
            for (size_t i = 0; i < plen; i++) {
                char a = tmp_line[i];
                char b = tmp_pat[i];
                if (ignore_case) {
                    a = lower_char(a);
                    b = lower_char(b);
                }
                if (a != b) {
                    res = 0;
                    break;
                }
            }
        }
    } else if (anchor_end) {
        size_t ll = strlen(tmp_line);
        if (ll < plen) {
            res = 0;
        } else {
            res = 1;
            for (size_t i = 0; i < plen; i++) {
                char a = tmp_line[ll - plen + i];
                char b = tmp_pat[i];
                if (ignore_case) {
                    a = lower_char(a);
                    b = lower_char(b);
                }
                if (a != b) {
                    res = 0;
                    break;
                }
            }
        }
    } else {
        res = match_at(tmp_line, tmp_pat, ignore_case);
    }
    kfree(tmp_pat);
    kfree(tmp_line);
    return res;
}

static int grep_stream(struct stream *st, const char *pat, int count_only,
                       int quiet, int invert, int ignore_case, int number,
                       uint64_t *match_count)
{
    size_t pos = 0;
    uint64_t lineno = 0;
    uint64_t matches = 0;
    while (pos <= st->len) {
        if (pos == st->len && st->len > 0) {
            /* trailing text without newline already handled below */
            break;
        }
        if (pos == st->len) {
            break;
        }
        size_t start = pos;
        while (pos < st->len && st->data[pos] != '\n') {
            pos++;
        }
        size_t llen = pos - start;
        if (llen > 0 && st->data[start + llen - 1] == '\r') {
            llen--;
        }
        lineno++;
        int m = line_matches(st->data + start, llen, pat, ignore_case);
        if (invert) m = !m;
        if (m) {
            matches++;
            if (quiet) {
                break;
            }
            if (!count_only) {
                if (number) {
                    out_u64(lineno, 10, 0);
                    console_putc(':');
                }
                for (size_t k = 0; k < llen; k++) {
                    console_putc(st->data[start + k]);
                }
                console_putc('\n');
            }
        }
        if (pos < st->len && st->data[pos] == '\n') {
            pos++;
        }
    }
    *match_count = matches;
    return matches > 0 ? 0 : 1;
}

static int u_grep(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    int count_only = 0, quiet = 0, invert = 0, ignore_case = 0, number = 0;
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        for (size_t j = 1; argv[i][j] != '\0'; j++) {
            char c = argv[i][j];
            if (c == 'c') count_only = 1;
            else if (c == 'q') quiet = 1;
            else if (c == 'v') invert = 1;
            else if (c == 'i') ignore_case = 1;
            else if (c == 'n') number = 1;
            else {
                console_puterrs("zbash: grep: unsupported option: -");
                console_puterrc(c);
                console_puterrc('\n');
                return 2;
            }
        }
        i++;
    }
    if (i >= argc) {
        console_puterrs("zbash: grep: usage: grep [options] pattern [file...]\n");
        return 2;
    }
    const char *pat = argv[i++];
    int status = 0;

    if (i >= argc) {
        struct stream st;
        stream_stdin(ctx, &st);
        uint64_t m = 0;
        int rc = grep_stream(&st, pat, count_only, quiet, invert, ignore_case,
                             number, &m);
        if (count_only && !quiet) {
            out_u64(m, 10, 0);
            console_putc('\n');
        }
        if (ctx != NULL) {
            ctx->in_pos = ctx->in_len;
        }
        stream_release(&st);
        status = rc;
        return status;
    }

    uint64_t total = 0;
    int any_match = 0;
    for (; i < argc; i++) {
        struct stream st;
        if (stream_from_arg(sh, argv[i], &st) != 0) {
            status = 2;
            continue;
        }
        uint64_t m = 0;
        int rc = grep_stream(&st, pat, count_only, quiet, invert, ignore_case,
                             number, &m);
        stream_release(&st);
        total += m;
        if (rc == 0) {
            any_match = 1;
        }
        if (count_only && !quiet) {
            out_u64(m, 10, 0);
            console_putc(' ');
            console_puts(argv[i]);
            console_putc('\n');
        }
    }
    if (status == 0) {
        status = any_match ? 0 : 1;
    }
    (void)total;
    return status;
}

/* ------------------------------------------------------------------ */
/* head                                                               */
/* ------------------------------------------------------------------ */

static int u_head(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    int n = 10;
    size_t byte_count = 0;
    int by_bytes = 0;
    int i = 1;
    if (i < argc && (strcmp(argv[i], "-n") == 0 ||
                     strcmp(argv[i], "-c") == 0) && i + 1 < argc) {
        int64_t v;
        if (!zb_parse_int(argv[i + 1], &v) || v < 0) {
            console_puterrs("zbash: head: invalid count\n");
            return 1;
        }
        by_bytes = strcmp(argv[i], "-c") == 0;
        if (by_bytes) byte_count = (size_t)v;
        else n = (int)v;
        i += 2;
    }

    struct stream st;
    if (i < argc) {
        if (stream_from_arg(sh, argv[i], &st) != 0) {
            return 1;
        }
    } else {
        stream_stdin(ctx, &st);
    }

    if (by_bytes) {
        size_t emit = byte_count < st.len ? byte_count : st.len;
        for (size_t k = 0; k < emit; k++) console_putc(st.data[k]);
        if (emit > 0 && st.data[emit - 1] != '\n') console_putc('\n');
        if (ctx != NULL && i >= argc) ctx->in_pos = ctx->in_len;
        stream_release(&st);
        return 0;
    }
    int lines = 0;
    size_t k = 0;
    while (k < st.len && lines < n) {
        char c = st.data[k++];
        console_putc(c);
        if (c == '\n') {
            lines++;
        }
    }
    if (ctx != NULL && i >= argc) {
        ctx->in_pos = ctx->in_len;
    }
    stream_release(&st);
    return 0;
}

/* ------------------------------------------------------------------ */
/* line helpers: tail, sort, uniq                                     */
/* ------------------------------------------------------------------ */

struct u_line {
    const char *p;
    size_t len;
};

static int u_split_lines(const char *data, size_t len, struct u_line **out,
                         size_t *out_n)
{
    *out = NULL;
    *out_n = 0;
    size_t n = 0;
    for (size_t i = 0; i < len;) {
        size_t end = i;
        while (end < len && data[end] != '\n') {
            end++;
        }
        n++;
        i = end < len ? end + 1 : end;
    }
    if (n == 0) {
        return 0;
    }
    struct u_line *lines = (struct u_line *)kmalloc(n * sizeof(*lines));
    if (lines == NULL) {
        return -1;
    }
    size_t k = 0;
    for (size_t i = 0; i < len;) {
        size_t end = i;
        while (end < len && data[end] != '\n') {
            end++;
        }
        lines[k].p = data + i;
        lines[k].len = end - i;
        k++;
        i = end < len ? end + 1 : end;
    }
    *out = lines;
    *out_n = n;
    return 0;
}

static int u_line_cmp_lex(const struct u_line *a, const struct u_line *b)
{
    size_t m = a->len < b->len ? a->len : b->len;
    int c = memcmp(a->p, b->p, m);
    if (c != 0) {
        return c;
    }
    if (a->len < b->len) {
        return -1;
    }
    if (a->len > b->len) {
        return 1;
    }
    return 0;
}

static int u_line_eq(const struct u_line *a, const struct u_line *b)
{
    return a->len == b->len && memcmp(a->p, b->p, a->len) == 0;
}

static int64_t u_line_num(const struct u_line *s)
{
    size_t i = 0;
    while (i < s->len && (s->p[i] == ' ' || s->p[i] == '\t')) {
        i++;
    }
    int neg = 0;
    if (i < s->len && (s->p[i] == '+' || s->p[i] == '-')) {
        neg = (s->p[i] == '-');
        i++;
    }
    uint64_t v = 0;
    while (i < s->len && s->p[i] >= '0' && s->p[i] <= '9') {
        v = v * 10u + (uint64_t)(s->p[i] - '0');
        i++;
    }
    return neg ? -(int64_t)v : (int64_t)v;
}

static int u_line_cmp(const struct u_line *a, const struct u_line *b,
                      int reverse, int numeric)
{
    int c;
    if (numeric) {
        int64_t av = u_line_num(a);
        int64_t bv = u_line_num(b);
        c = av < bv ? -1 : (av > bv ? 1 : 0);
    } else {
        c = u_line_cmp_lex(a, b);
    }
    return reverse ? -c : c;
}

static void u_sort_merge(struct u_line *a, struct u_line *tmp, size_t lo,
                         size_t hi, int reverse, int numeric)
{
    if (hi - lo < 2) {
        return;
    }
    size_t mid = lo + (hi - lo) / 2;
    u_sort_merge(a, tmp, lo, mid, reverse, numeric);
    u_sort_merge(a, tmp, mid, hi, reverse, numeric);
    size_t i = lo;
    size_t j = mid;
    size_t k = lo;
    while (i < mid && j < hi) {
        if (u_line_cmp(&a[i], &a[j], reverse, numeric) <= 0) {
            tmp[k++] = a[i++];
        } else {
            tmp[k++] = a[j++];
        }
    }
    while (i < mid) {
        tmp[k++] = a[i++];
    }
    while (j < hi) {
        tmp[k++] = a[j++];
    }
    for (size_t t = lo; t < hi; t++) {
        a[t] = tmp[t];
    }
}

static void u_print_line(const struct u_line *s)
{
    for (size_t i = 0; i < s->len; i++) {
        console_putc(s->p[i]);
    }
    console_putc('\n');
}

static int u_tail(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    int n = 10;
    int i = 1;
    if (i < argc && strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
        int64_t v;
        if (!zb_parse_int(argv[i + 1], &v) || v < 0) {
            console_puterrs("tail: invalid line count\n");
            return 1;
        }
        n = (int)v;
        i += 2;
    }
    struct stream st;
    if (i < argc) {
        if (stream_from_arg(sh, argv[i], &st) != 0) {
            return 1;
        }
    } else {
        stream_stdin(ctx, &st);
    }
    size_t start = st.len;
    if (n > 0 && st.len > 0) {
        size_t scan = st.len;
        if (st.data[scan - 1] == '\n') {
            scan--;
        }
        int nl = 0;
        start = 0;
        while (scan > 0) {
            scan--;
            if (st.data[scan] == '\n') {
                nl++;
                if (nl == n) {
                    start = scan + 1;
                    break;
                }
            }
        }
    }
    for (size_t k = start; k < st.len; k++) {
        console_putc(st.data[k]);
    }
    if (ctx != NULL && i >= argc) {
        ctx->in_pos = ctx->in_len;
    }
    stream_release(&st);
    return 0;
}

static int u_sort(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    int reverse = 0, unique = 0, numeric = 0;
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        for (size_t j = 1; argv[i][j] != '\0'; j++) {
            char c = argv[i][j];
            if (c == 'r') reverse = 1;
            else if (c == 'u') unique = 1;
            else if (c == 'n') numeric = 1;
            else {
                console_puterrs("sort: invalid option: -");
                console_puterrc(c);
                console_puterrc('\n');
                return 2;
            }
        }
        i++;
    }
    struct stream st;
    int from_stdin = (i >= argc);
    if (!from_stdin) {
        if (stream_from_arg(sh, argv[i], &st) != 0) {
            return 1;
        }
    } else {
        stream_stdin(ctx, &st);
    }
    struct u_line *lines = NULL;
    size_t n = 0;
    if (u_split_lines(st.data, st.len, &lines, &n) != 0) {
        console_puterrs("sort: out of memory\n");
        stream_release(&st);
        return 1;
    }
    if (n > 1) {
        struct u_line *tmp = (struct u_line *)kmalloc(n * sizeof(*tmp));
        if (tmp == NULL) {
            kfree(lines);
            console_puterrs("sort: out of memory\n");
            stream_release(&st);
            return 1;
        }
        u_sort_merge(lines, tmp, 0, n, reverse, numeric);
        kfree(tmp);
    }
    for (size_t k = 0; k < n; k++) {
        if (unique && k > 0 &&
            u_line_cmp(&lines[k - 1], &lines[k], reverse, numeric) == 0) {
            continue;
        }
        u_print_line(&lines[k]);
    }
    if (from_stdin && ctx != NULL) {
        ctx->in_pos = ctx->in_len;
    }
    kfree(lines);
    stream_release(&st);
    return 0;
}

static int u_uniq(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    int count_only = 0;
    int i = 1;
    if (i < argc && strcmp(argv[i], "-c") == 0) {
        count_only = 1;
        i++;
    }
    struct stream st;
    int from_stdin = (i >= argc);
    if (!from_stdin) {
        if (stream_from_arg(sh, argv[i], &st) != 0) {
            return 1;
        }
    } else {
        stream_stdin(ctx, &st);
    }
    struct u_line *lines = NULL;
    size_t n = 0;
    if (u_split_lines(st.data, st.len, &lines, &n) != 0) {
        console_puterrs("uniq: out of memory\n");
        stream_release(&st);
        return 1;
    }
    size_t k = 0;
    while (k < n) {
        size_t j = k + 1;
        while (j < n && u_line_eq(&lines[k], &lines[j])) {
            j++;
        }
        if (count_only) {
            out_u64((uint64_t)(j - k), 10, 0);
            console_putc(' ');
        }
        u_print_line(&lines[k]);
        k = j;
    }
    if (from_stdin && ctx != NULL) {
        ctx->in_pos = ctx->in_len;
    }
    kfree(lines);
    stream_release(&st);
    return 0;
}

/* ------------------------------------------------------------------ */
/* ls                                                                 */
/* ------------------------------------------------------------------ */

#define LS_MAX_ENTRIES 192

struct ls_entry {
    const char *name;
    int is_dir;
    uint64_t size;
};

static void ls_add(struct ls_entry *e, int *n, const char *name, int is_dir,
                   uint64_t size)
{
    for (int i = 0; i < *n; i++) {
        if (strcmp(e[i].name, name) == 0) {
            /* A RAM file shadows a same-named read-only VFS file. */
            e[i].is_dir = is_dir;
            e[i].size = size;
            return;
        }
    }
    if (*n >= LS_MAX_ENTRIES) {
        return;
    }
    e[*n].name = name;
    e[*n].is_dir = is_dir;
    e[*n].size = size;
    (*n)++;
}

static void ls_sort(struct ls_entry *e, int n)
{
    for (int i = 1; i < n; i++) {
        struct ls_entry tmp = e[i];
        int j = i;
        while (j > 0 && strcmp(e[j - 1].name, tmp.name) > 0) {
            e[j] = e[j - 1];
            j--;
        }
        e[j] = tmp;
    }
}

static int ls_direct_child(const char *file, const char *dir,
                           const char **base)
{
    if (strcmp(dir, "/") == 0) {
        if (file[0] != '/' || file[1] == '\0' ||
            strchr(file + 1, '/') != NULL) {
            return 0;
        }
        *base = file + 1;
        return 1;
    }
    size_t dl = strlen(dir);
    if (strncmp(file, dir, dl) != 0 || file[dl] != '/') {
        return 0;
    }
    const char *name = file + dl + 1;
    if (name[0] == '\0' || strchr(name, '/') != NULL) {
        return 0;
    }
    *base = name;
    return 1;
}

static void ls_print_entry(const struct ls_entry *e, int longfmt, int markdirs)
{
    if (longfmt) {
        console_putc(e->is_dir ? 'd' : '-');
        console_putc(' ');
        struct zb_buf b;
        zb_buf_init(&b);
        zb_buf_put_u64(&b, e->size, 10, 0);
        const char *num = zb_buf_cstr(&b);
        size_t nl = strlen(num);
        for (size_t k = nl; k < 8; k++) {
            console_putc(' ');
        }
        console_puts(num);
        zb_buf_free(&b);
        console_putc(' ');
    }
    console_puts(e->name);
    if (e->is_dir && markdirs) {
        console_putc('/');
    }
    console_putc('\n');
}

static void ls_list_dir(struct zbash *sh, struct vfs_node *dir,
                        const char *resolved, int longfmt, int showall,
                        int markdirs)
{
    struct ls_entry entries[LS_MAX_ENTRIES];
    int n = 0;

    if (showall) {
        ls_add(entries, &n, ".", 1, 0);
        ls_add(entries, &n, "..", 1, 0);
    }
    if (dir != NULL) {
        for (struct vfs_node *c = dir->children; c != NULL; c = c->next) {
            ls_add(entries, &n, c->name, c->type == ZDT_DIR,
                   c->type == ZDT_FILE ? c->size : 0);
        }
    }
    for (struct zb_ramfile *f = sh->files; f != NULL; f = f->next) {
        if (f->vfs_node != NULL) continue;
        const char *base = NULL;
        if (ls_direct_child(f->name, resolved, &base)) {
            ls_add(entries, &n, base, 0, f->len);
        }
    }
    for (struct zb_ramdir *d = sh->dirs; d != NULL; d = d->next) {
        const char *base = NULL;
        if (ls_direct_child(d->name, resolved, &base)) {
            ls_add(entries, &n, base, 1, 0);
        }
    }
    ls_sort(entries, n);
    for (int i = 0; i < n; i++) {
        ls_print_entry(&entries[i], longfmt, markdirs);
    }
}

/* Console-backed path completion for the interactive line editor (shell.c).
 * `word` is the current shell word. Writes the completed replacement word
 * into out (including any trailing '/' for a unique directory). Return:
 *   0 = no match
 *   1 = single match completed (out set; *is_dir reports directory)
 *   2 = several matches with no common-prefix progress; candidates were
 *       printed to the console, one per line
 *   3 = several matches; out holds the extended common prefix
 */
int zbash_complete_path(struct zbash *sh, const char *word, char *out,
                        size_t cap, int *is_dir)
{
    if (is_dir != NULL) {
        *is_dir = 0;
    }
    if (sh == NULL || word == NULL || out == NULL || cap < 2) {
        return 0;
    }

    const char *slash = strchr(word, '/');
    const char *last_slash = NULL;
    while (slash != NULL) {
        last_slash = slash;
        slash = strchr(slash + 1, '/');
    }
    const char *base = word;
    size_t prefix_len = 0;
    char dirword[ZEROS_PATH_MAX];
    if (last_slash != NULL) {
        prefix_len = (size_t)(last_slash - word) + 1;
        if (prefix_len >= sizeof(dirword)) {
            return 0;
        }
        memcpy(dirword, word, prefix_len);
        dirword[prefix_len] = '\0';
        base = last_slash + 1;
    } else {
        dirword[0] = '.';
        dirword[1] = '\0';
    }

    char resolved[ZEROS_PATH_MAX];
    if (zb_path_resolve(sh, dirword, resolved, sizeof(resolved)) != 0) {
        return 0;
    }
    if (!zb_is_dir_abs(sh, resolved)) {
        return 0;
    }
    struct vfs_node *dir = NULL;
    if (vfs_lookup(vfs_root(), resolved, &dir) != 0 || dir == NULL ||
        dir->type != ZDT_DIR) {
        dir = NULL; /* RAM-only directory */
    }

    struct ls_entry entries[LS_MAX_ENTRIES];
    int n = 0;
    size_t blen = strlen(base);
    int show_hidden = (blen > 0 && base[0] == '.');

    if (dir != NULL) {
        for (struct vfs_node *c = dir->children; c != NULL; c = c->next) {
            if (!show_hidden && c->name[0] == '.') {
                continue;
            }
            if (strncmp(c->name, base, blen) != 0) {
                continue;
            }
            ls_add(entries, &n, c->name, c->type == ZDT_DIR, 0);
        }
    }
    for (struct zb_ramfile *f = sh->files; f != NULL; f = f->next) {
        if (f->vfs_node != NULL) continue;
        const char *child = NULL;
        if (!ls_direct_child(f->name, resolved, &child)) {
            continue;
        }
        if (!show_hidden && child[0] == '.') {
            continue;
        }
        if (strncmp(child, base, blen) != 0) {
            continue;
        }
        ls_add(entries, &n, child, 0, f->len);
    }
    for (struct zb_ramdir *d = sh->dirs; d != NULL; d = d->next) {
        const char *child = NULL;
        if (!ls_direct_child(d->name, resolved, &child)) {
            continue;
        }
        if (!show_hidden && child[0] == '.') {
            continue;
        }
        if (strncmp(child, base, blen) != 0) {
            continue;
        }
        ls_add(entries, &n, child, 1, 0);
    }
    if (n == 0) {
        return 0;
    }
    ls_sort(entries, n);

    size_t lcp = strlen(entries[0].name);
    for (int i = 1; i < n; i++) {
        const char *nm = entries[i].name;
        size_t j = 0;
        while (j < lcp && nm[j] != '\0' && entries[0].name[j] == nm[j]) {
            j++;
        }
        lcp = j;
    }

    if (n == 1) {
        const char *nm = entries[0].name;
        size_t nlen = strlen(nm);
        size_t total = prefix_len + nlen + (entries[0].is_dir ? 1 : 0);
        if (total + 1 > cap) {
            return 0;
        }
        if (prefix_len > 0) {
            memcpy(out, word, prefix_len);
        }
        memcpy(out + prefix_len, nm, nlen);
        size_t pos = prefix_len + nlen;
        if (entries[0].is_dir) {
            out[pos++] = '/';
        }
        out[pos] = '\0';
        if (is_dir != NULL) {
            *is_dir = entries[0].is_dir;
        }
        return 1;
    }

    if (lcp > blen) {
        size_t total = prefix_len + lcp;
        if (total + 1 > cap) {
            return 0;
        }
        if (prefix_len > 0) {
            memcpy(out, word, prefix_len);
        }
        memcpy(out + prefix_len, entries[0].name, lcp);
        out[total] = '\0';
        return 3;
    }

    for (int i = 0; i < n; i++) {
        console_puts(entries[i].name);
        if (entries[i].is_dir) {
            console_putc('/');
        }
        console_putc('\n');
    }
    return 2;
}

static int u_ls(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    (void)ctx;
    int longfmt = 0;
    int showall = 0;
    int markdirs = 0;
    int i = 1;

    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        for (size_t j = 1; argv[i][j] != '\0'; j++) {
            char c = argv[i][j];
            if (c == 'l') longfmt = 1;
            else if (c == 'a') showall = 1;
            else if (c == '1') { /* one entry per line is already the format */ }
            else if (c == 'F') markdirs = 1;
            else {
                console_puterrs("ls: invalid option: -");
                console_puterrc(c);
                console_puterrc('\n');
                return 2;
            }
        }
        i++;
    }

    int nops = argc - i;
    int status = 0;
    int printed = 0;
    int end = (nops == 0) ? i + 1 : argc;
    for (int k = i; k < end; k++) {
        const char *arg = (nops == 0) ? "." : argv[k];
        char resolved[ZEROS_PATH_MAX];
        if (zb_path_resolve(sh, arg, resolved, sizeof(resolved)) != 0) {
            console_puterrs("ls: cannot access '");
            console_puterrs(arg);
            console_puterrs("': File name too long\n");
            status = 1;
            continue;
        }
        struct vfs_node *node = NULL;
        int vfs_ok = vfs_lookup(vfs_root(), resolved, &node) == 0 &&
                     node != NULL;
        enum zb_path_kind kind = zb_path_kind_abs(sh, resolved);
        int is_dir = kind == ZB_PATH_RAM_DIR || kind == ZB_PATH_VFS_DIR;
        if (is_dir) {
            if (nops > 1) {
                if (printed) {
                    console_putc('\n');
                }
                console_puts(arg);
                console_puts(":\n");
            }
            struct vfs_node *dirnode =
                (kind == ZB_PATH_VFS_DIR && vfs_ok) ? node : NULL;
            ls_list_dir(sh, dirnode, resolved, longfmt, showall, markdirs);
            printed = 1;
            continue;
        }

        struct zb_ramfile *rf = zb_file_find(sh, arg);
        uint64_t size = 0;
        int exists = 0;
        if (kind == ZB_PATH_RAM_FILE && rf != NULL) {
            exists = 1;
            size = rf->vfs_node != NULL ? rf->vfs_node->size : rf->len;
        } else if (kind == ZB_PATH_VFS_FILE && vfs_ok) {
            exists = 1;
            size = node->size;
        }
        if (!exists) {
            console_puterrs("ls: cannot access '");
            console_puterrs(arg);
            console_puterrs("': No such file or directory\n");
            status = 1;
            continue;
        }
        struct ls_entry e;
        e.name = arg;
        e.is_dir = is_dir;
        e.size = size;
        ls_print_entry(&e, longfmt, markdirs);
        printed = 1;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* dispatcher                                                         */
/* ------------------------------------------------------------------ */

int zb_run_util(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    if (argc <= 0) {
        return -1;
    }
    const char *cmd = argv[0];
    if (strcmp(cmd, "cat") == 0) {
        return u_cat(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "tee") == 0) {
        return u_tee(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "ls") == 0) {
        return u_ls(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "wc") == 0) {
        return u_wc(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "tr") == 0) {
        return u_tr(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "grep") == 0) {
        return u_grep(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "head") == 0) {
        return u_head(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "tail") == 0) {
        return u_tail(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "sort") == 0) {
        return u_sort(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "uniq") == 0) {
        return u_uniq(sh, ctx, argc, argv);
    }
    (void)print_escaped_char;
    return -1;
}
