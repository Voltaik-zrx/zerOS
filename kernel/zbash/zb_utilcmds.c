#include <zerox/zbash.h>
#include "zb_internal.h"
#include <zerox/console.h>
#include <zerox/kheap.h>
#include <zerox/string.h>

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
        console_puts("zbash: ");
        console_puts(name);
        if (rc == -2) {
            console_puts(": Is a directory\n");
        } else if (rc == -3) {
            console_puts(": out of memory\n");
        } else {
            console_puts(": No such file\n");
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
    if (argc == 1) {
        struct stream st;
        stream_stdin(ctx, &st);
        for (size_t i = 0; i < st.len; i++) {
            console_putc(st.data[i]);
        }
        if (ctx != NULL) {
            ctx->in_pos = ctx->in_len;
        }
        stream_release(&st);
        return 0;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        struct stream st;
        if (stream_from_arg(sh, argv[i], &st) != 0) {
            status = 1;
            continue;
        }
        for (size_t j = 0; j < st.len; j++) {
            console_putc(st.data[j]);
        }
        stream_release(&st);
    }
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
                console_puts("zbash: wc: unsupported option: -");
                console_putc(argv[i][j]);
                console_putc('\n');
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
        console_puts("zbash: tr: usage: tr [-d] set1 [set2]\n");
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
                console_puts("zbash: grep: unsupported option: -");
                console_putc(c);
                console_putc('\n');
                return 2;
            }
        }
        i++;
    }
    if (i >= argc) {
        console_puts("zbash: grep: usage: grep [options] pattern [file...]\n");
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
    int i = 1;
    if (i < argc && strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
        int64_t v;
        if (!zb_parse_int(argv[i + 1], &v) || v < 0) {
            console_puts("zbash: head: invalid line count\n");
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
    (void)print_escaped_char;
    return -1;
}
