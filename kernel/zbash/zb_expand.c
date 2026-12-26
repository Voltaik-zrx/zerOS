#include <zerox/zbash.h>
#include "zb_internal.h"
#include <zerox/console.h>
#include <zerox/kheap.h>
#include <zerox/string.h>

/* ------------------------------------------------------------------ */
/* arithmetic expansion $(( ... ))                                    */
/* ------------------------------------------------------------------ */

struct arith {
    struct zbash *sh;
    const char *s;
    size_t len;
    size_t i;
    int err;
};

static void a_error(struct arith *a, const char *msg)
{
    if (!a->err) {
        a->err = 1;
        console_puts("zbash: arithmetic: ");
        console_puts(msg);
        console_puts("\n");
    }
}

static void a_ws(struct arith *a)
{
    while (a->i < a->len &&
           (a->s[a->i] == ' ' || a->s[a->i] == '\t' || a->s[a->i] == '\n')) {
        a->i++;
    }
}

static int64_t a_ternary(struct arith *a);

static int64_t a_primary(struct arith *a)
{
    a_ws(a);
    if (a->i >= a->len) {
        a_error(a, "missing operand");
        return 0;
    }

    char c = a->s[a->i];
    if (c == '(') {
        a->i++;
        int64_t v = a_ternary(a);
        a_ws(a);
        if (a->i >= a->len || a->s[a->i] != ')') {
            a_error(a, "missing ')'");
            return 0;
        }
        a->i++;
        return v;
    }

    if (c == '$') {
        a->i++;
        a_ws(a);
        if (a->i < a->len && a->s[a->i] == '(') {
            /* nested arithmetic is not supported; treat as error */
            a_error(a, "unsupported nested expansion");
            return 0;
        }
        if (a->i < a->len && a->s[a->i] >= '0' && a->s[a->i] <= '9') {
            int idx = 0;
            while (a->i < a->len && a->s[a->i] >= '0' && a->s[a->i] <= '9') {
                idx = idx * 10 + (a->s[a->i] - '0');
                a->i++;
            }
            if (idx == 0 || idx > a->sh->pos.count) {
                return 0;
            }
            const char *pv = a->sh->pos.items[idx - 1];
            if (pv == NULL || *pv == '\0') {
                return 0;
            }
            int64_t out = 0;
            if (!zb_parse_int(pv, &out)) {
                a_error(a, "parameter is not an integer");
                return 0;
            }
            return out;
        }
        if (a->i < a->len && a->s[a->i] == '?') {
            a->i++;
            return a->sh->last_status;
        }
        if (a->i < a->len && a->s[a->i] == '#') {
            a->i++;
            return a->sh->pos.count;
        }
        c = a->i < a->len ? a->s[a->i] : '\0';
    }

    if ((c >= '0' && c <= '9') || zb_is_name_start(c)) {
        if (c >= '0' && c <= '9') {
            uint64_t v = 0;
            if (a->s[a->i] == '0' && a->i + 1 < a->len &&
                (a->s[a->i + 1] == 'x' || a->s[a->i + 1] == 'X')) {
                a->i += 2;
                int digits = 0;
                while (a->i < a->len) {
                    char h = a->s[a->i];
                    uint64_t d;
                    if (h >= '0' && h <= '9') d = (uint64_t)(h - '0');
                    else if (h >= 'a' && h <= 'f') d = (uint64_t)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') d = (uint64_t)(h - 'A' + 10);
                    else break;
                    v = v * 16u + d;
                    a->i++;
                    digits++;
                }
                if (digits == 0) {
                    a_error(a, "bad hexadecimal number");
                }
                return (int64_t)v;
            }
            while (a->i < a->len && a->s[a->i] >= '0' && a->s[a->i] <= '9') {
                v = v * 10u + (uint64_t)(a->s[a->i] - '0');
                a->i++;
            }
            return (int64_t)v;
        }

        char name[64];
        size_t n = 0;
        while (a->i < a->len && zb_is_name_char(a->s[a->i])) {
            if (n + 1 < sizeof(name)) {
                name[n++] = a->s[a->i];
            }
            a->i++;
        }
        name[n] = '\0';
        const char *val = zb_var_get(a->sh, name);
        if (val == NULL || *val == '\0') {
            return 0;
        }
        int64_t out = 0;
        if (!zb_parse_int(val, &out)) {
            a_error(a, "variable is not an integer");
            return 0;
        }
        return out;
    }

    a_error(a, "unexpected character");
    return 0;
}

static int64_t a_unary(struct arith *a)
{
    a_ws(a);
    if (a->i < a->len) {
        char c = a->s[a->i];
        if (c == '+' || c == '-' || c == '!' || c == '~') {
            a->i++;
            int64_t v = a_unary(a);
            if (c == '+') return v;
            if (c == '-') return (int64_t)(0u - (uint64_t)v);
            if (c == '!') return v == 0 ? 1 : 0;
            return (int64_t)(~(uint64_t)v);
        }
    }
    return a_primary(a);
}

static int64_t a_mul(struct arith *a)
{
    int64_t v = a_unary(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i >= a->len) break;
        char c = a->s[a->i];
        if (c != '*' && c != '/' && c != '%') break;
        if (c == '*' && a->i + 1 < a->len && a->s[a->i + 1] == '*') {
            /* ** exponentiation not supported; treat as error */
            a_error(a, "unsupported operator '**'");
            break;
        }
        a->i++;
        int64_t r = a_unary(a);
        if (a->err) break;
        if ((c == '/' || c == '%') && r == 0) {
            a_error(a, "division by zero");
            break;
        }
        if (c == '*') {
            v = (int64_t)((uint64_t)v * (uint64_t)r);
        } else if (v == (int64_t)0x8000000000000000ULL && r == -1) {
            a_error(a, "arithmetic overflow");
            break;
        } else if (c == '/') {
            v = v / r;
        } else {
            v = v % r;
        }
    }
    return v;
}

static int64_t a_add(struct arith *a)
{
    int64_t v = a_mul(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i >= a->len) break;
        char c = a->s[a->i];
        if (c != '+' && c != '-') break;
        a->i++;
        int64_t r = a_mul(a);
        if (a->err) break;
        if (c == '+') v = (int64_t)((uint64_t)v + (uint64_t)r);
        else v = (int64_t)((uint64_t)v - (uint64_t)r);
    }
    return v;
}

static int64_t a_shift(struct arith *a)
{
    int64_t v = a_add(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i + 1 >= a->len) break;
        if (a->s[a->i] == '<' && a->s[a->i + 1] == '<') {
            a->i += 2;
            int64_t r = a_add(a);
            v = (int64_t)((uint64_t)v << (unsigned)(r & 63));
        } else if (a->s[a->i] == '>' && a->s[a->i + 1] == '>') {
            a->i += 2;
            int64_t r = a_add(a);
            v = (int64_t)((uint64_t)v >> (unsigned)(r & 63));
        } else {
            break;
        }
    }
    return v;
}

static int64_t a_rel(struct arith *a)
{
    int64_t v = a_shift(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i >= a->len) break;
        int op = 0; /* 1:< 2:<= 3:> 4:>= */
        if (a->s[a->i] == '<') {
            if (a->i + 1 < a->len && a->s[a->i + 1] == '=') { op = 2; a->i += 2; }
            else if (a->i + 1 < a->len && a->s[a->i + 1] == '<') break;
            else { op = 1; a->i++; }
        } else if (a->s[a->i] == '>') {
            if (a->i + 1 < a->len && a->s[a->i + 1] == '=') { op = 4; a->i += 2; }
            else if (a->i + 1 < a->len && a->s[a->i + 1] == '>') break;
            else { op = 3; a->i++; }
        } else {
            break;
        }
        int64_t r = a_shift(a);
        if (a->err) break;
        if (op == 1) v = v < r;
        else if (op == 2) v = v <= r;
        else if (op == 3) v = v > r;
        else v = v >= r;
    }
    return v;
}

static int64_t a_eq(struct arith *a)
{
    int64_t v = a_rel(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i + 1 >= a->len) break;
        int op = 0; /* 1 == 2 != */
        if (a->s[a->i] == '=' && a->s[a->i + 1] == '=') { op = 1; a->i += 2; }
        else if (a->s[a->i] == '!' && a->s[a->i + 1] == '=') { op = 2; a->i += 2; }
        else break;
        int64_t r = a_rel(a);
        if (a->err) break;
        v = (op == 1) ? (v == r) : (v != r);
    }
    return v;
}

static int64_t a_bitand(struct arith *a)
{
    int64_t v = a_eq(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i >= a->len) break;
        if (a->s[a->i] != '&' ||
            (a->i + 1 < a->len && a->s[a->i + 1] == '&')) break;
        a->i++;
        int64_t r = a_eq(a);
        v &= r;
    }
    return v;
}

static int64_t a_bitxor(struct arith *a)
{
    int64_t v = a_bitand(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i >= a->len) break;
        if (a->s[a->i] != '^') break;
        a->i++;
        int64_t r = a_bitand(a);
        v ^= r;
    }
    return v;
}

static int64_t a_bitor(struct arith *a)
{
    int64_t v = a_bitxor(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i >= a->len) break;
        if (a->s[a->i] != '|' ||
            (a->i + 1 < a->len && a->s[a->i + 1] == '|')) break;
        a->i++;
        int64_t r = a_bitxor(a);
        v |= r;
    }
    return v;
}

static int64_t a_logand(struct arith *a)
{
    int64_t v = a_bitor(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i + 1 >= a->len) break;
        if (a->s[a->i] != '&' || a->s[a->i + 1] != '&') break;
        a->i += 2;
        int64_t r = a_bitor(a);
        v = (v != 0 && r != 0) ? 1 : 0;
    }
    return v;
}

static int64_t a_logor(struct arith *a)
{
    int64_t v = a_logand(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i + 1 >= a->len) break;
        if (a->s[a->i] != '|' || a->s[a->i + 1] != '|') break;
        a->i += 2;
        int64_t r = a_logand(a);
        v = (v != 0 || r != 0) ? 1 : 0;
    }
    return v;
}

static int64_t a_ternary(struct arith *a)
{
    int64_t cond = a_logor(a);
    a_ws(a);
    if (!a->err && a->i < a->len && a->s[a->i] == '?') {
        a->i++;
        int64_t yes = a_ternary(a);
        a_ws(a);
        if (a->i >= a->len || a->s[a->i] != ':') {
            a_error(a, "missing ':' in ternary expression");
            return 0;
        }
        a->i++;
        int64_t no = a_ternary(a);
        return cond != 0 ? yes : no;
    }
    return cond;
}

int zb_eval_arith(struct zbash *sh, const char *expr, size_t len, int64_t *out)
{
    struct arith a;
    a.sh = sh;
    a.s = expr;
    a.len = len;
    a.i = 0;
    a.err = 0;

    int64_t v = a_ternary(&a);
    a_ws(&a);
    if (!a.err && a.i != a.len) {
        a_error(&a, "unexpected trailing characters");
    }
    if (a.err) {
        return -1;
    }
    *out = v;
    return 0;
}

/* ------------------------------------------------------------------ */
/* word expansion                                                     */
/* ------------------------------------------------------------------ */

struct exp_ctx {
    struct zbash *sh;
    int split;
    struct zb_fields *out;
    struct zb_buf cur;
    int started;
    int err;
};

static void exp_fail(struct exp_ctx *e, const char *msg)
{
    if (!e->err) {
        e->err = 1;
        console_puts("zbash: ");
        console_puts(msg);
        console_puts("\n");
    }
}

static void exp_putc(struct exp_ctx *e, char c)
{
    zb_buf_putc(&e->cur, c);
    e->started = 1;
}

static void exp_puts(struct exp_ctx *e, const char *s)
{
    if (s == NULL) {
        return;
    }
    zb_buf_puts(&e->cur, s);
    if (*s != '\0') {
        e->started = 1;
    }
}

static void exp_finish_field(struct exp_ctx *e)
{
    if (e->err) {
        return;
    }
    if (!e->started && e->cur.len == 0) {
        return;
    }
    if (e->cur.oom) {
        exp_fail(e, "out of memory");
        return;
    }
    size_t len = 0;
    char *s = zb_buf_take(&e->cur, &len);
    if (s == NULL) {
        exp_fail(e, "out of memory");
        return;
    }
    e->started = 0;
    if (zb_fields_push(e->out, s) != 0) {
        exp_fail(e, "out of memory");
    }
}

static void exp_unquoted_value(struct exp_ctx *e, const char *s, size_t n)
{
    if (!e->split) {
        if (n > 0) {
            zb_buf_putn(&e->cur, s, n);
            e->started = 1;
        }
        return;
    }
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (zb_is_ifs(c)) {
            if (e->cur.len > 0) {
                exp_finish_field(e);
            }
        } else {
            zb_buf_putc(&e->cur, c);
            e->started = 1;
        }
    }
}

static void exp_value(struct exp_ctx *e, const char *s, int quoted)
{
    if (s == NULL) {
        s = "";
    }
    if (quoted) {
        exp_puts(e, s);
        e->started = 1;
    } else {
        exp_unquoted_value(e, s, strlen(s));
    }
}

static void exp_number(struct exp_ctx *e, int64_t v, int quoted)
{
    struct zb_buf t;
    zb_buf_init(&t);
    zb_buf_put_i64(&t, v);
    exp_value(e, zb_buf_cstr(&t), quoted);
    zb_buf_free(&t);
}

static void exp_at_quoted(struct exp_ctx *e)
{
    struct zbash *sh = e->sh;
    int n = sh->pos.count;
    if (n == 0) {
        return;
    }
    if (n == 1) {
        exp_puts(e, sh->pos.items[0]);
        e->started = 1;
        return;
    }
    exp_puts(e, sh->pos.items[0]);
    e->started = 1;
    exp_finish_field(e);
    for (int i = 1; i < n - 1; i++) {
        char *copy = zb_strdup(sh->pos.items[i]);
        if (copy == NULL || zb_fields_push(e->out, copy) != 0) {
            exp_fail(e, "out of memory");
            return;
        }
    }
    exp_puts(e, sh->pos.items[n - 1]);
    e->started = 1;
}

static void exp_join_pos(struct exp_ctx *e, struct zb_buf *b)
{
    for (int i = 0; i < e->sh->pos.count; i++) {
        if (i > 0) {
            zb_buf_putc(b, ' ');
        }
        zb_buf_puts(b, e->sh->pos.items[i]);
    }
}

static void handle_dollar(struct exp_ctx *e, const char *raw, size_t n,
                          size_t *pi, int quoted);

static size_t find_cmdsub_end(const char *raw, size_t n, size_t start,
                              int *ok)
{
    int depth = 1;
    size_t i = start;
    *ok = 0;
    while (i < n) {
        char c = raw[i];
        if (c == '\\' && i + 1 < n) {
            i += 2;
            continue;
        }
        if (c == '\'') {
            i++;
            while (i < n && raw[i] != '\'') {
                i++;
            }
            if (i >= n) return n;
            i++;
            continue;
        }
        if (c == '"') {
            i++;
            while (i < n && raw[i] != '"') {
                if (raw[i] == '\\' && i + 1 < n) {
                    i += 2;
                } else {
                    i++;
                }
            }
            if (i >= n) return n;
            i++;
            continue;
        }
        if (c == '(') {
            depth++;
        } else if (c == ')') {
            depth--;
            if (depth == 0) {
                *ok = 1;
                return i;
            }
        }
        i++;
    }
    return n;
}

static size_t find_arith_end(const char *raw, size_t n, size_t start,
                             int *ok)
{
    int depth = 1;
    size_t i = start;
    *ok = 0;
    while (i < n) {
        char c = raw[i];
        if (c == '\\' && i + 1 < n) {
            i += 2;
            continue;
        }
        if (c == '\'') {
            i++;
            while (i < n && raw[i] != '\'') i++;
            if (i >= n) return n;
            i++;
            continue;
        }
        if (c == '"') {
            i++;
            while (i < n && raw[i] != '"') {
                if (raw[i] == '\\' && i + 1 < n) i += 2;
                else i++;
            }
            if (i >= n) return n;
            i++;
            continue;
        }
        if (c == '(') {
            depth++;
        } else if (c == ')') {
            if (depth > 1) {
                depth--;
            } else if (i + 1 < n && raw[i + 1] == ')') {
                *ok = 1;
                return i;
            } else {
                return n;
            }
        }
        i++;
    }
    return n;
}

static void emit_cmdsub_value(struct exp_ctx *e, const char *raw, size_t end,
                              int quoted)
{
    size_t len = 0;
    int status = 0;
    char *inner = zb_strndup(raw, end);
    if (inner == NULL) {
        exp_fail(e, "out of memory");
        return;
    }
    char *captured = zb_capture_source(e->sh, inner, &len, &status);
    kfree(inner);
    if (captured == NULL) {
        exp_fail(e, "out of memory");
        return;
    }
    while (len > 0 && captured[len - 1] == '\n') {
        len--;
    }
    char *trimmed = zb_strndup(captured, len);
    kfree(captured);
    if (trimmed == NULL) {
        exp_fail(e, "out of memory");
        return;
    }
    exp_value(e, trimmed, quoted);
    kfree(trimmed);
}

static int expand_param_content(struct exp_ctx *e, const char *raw,
                                size_t start, size_t end, int quoted)
{
    const char *content = raw + start;
    size_t clen = end - start;
    if (clen == 0) {
        exp_fail(e, "bad substitution");
        return -1;
    }

    /* ${#param} */
    int want_len = 0;
    size_t pos = 0;
    if (content[0] == '#') {
        want_len = 1;
        pos = 1;
        if (pos == clen) {
            /* ${#} is positional parameter count */
            exp_number(e, (int64_t)e->sh->pos.count, quoted);
            return 0;
        }
    }

    char name[128];
    size_t nlen = 0;
    int positional = 0;
    int pos_index = -1;
    char special = '\0';

    if (pos < clen && zb_is_name_start(content[pos])) {
        while (pos < clen && zb_is_name_char(content[pos])) {
            if (nlen + 1 < sizeof(name)) {
                name[nlen++] = content[pos];
            }
            pos++;
        }
        name[nlen] = '\0';
    } else if (pos < clen && content[pos] >= '0' && content[pos] <= '9') {
        int idx = 0;
        while (pos < clen && content[pos] >= '0' && content[pos] <= '9') {
            idx = idx * 10 + (content[pos] - '0');
            pos++;
        }
        positional = 1;
        pos_index = idx;
    } else if (pos < clen) {
        special = content[pos++];
        nlen = 1;
        name[0] = special;
        name[1] = '\0';
    } else {
        exp_fail(e, "bad substitution");
        return -1;
    }

    int has_op = 0;
    char op = '\0';
    const char *def = NULL;
    size_t def_len = 0;
    if (pos < clen) {
        if (content[pos] == ':' && pos + 1 < clen &&
            (content[pos + 1] == '-' || content[pos + 1] == '=' ||
             content[pos + 1] == '+' || content[pos + 1] == '?')) {
            has_op = 2; /* colon form */
            op = content[pos + 1];
            def = content + pos + 2;
            def_len = clen - (pos + 2);
        } else if (content[pos] == '-' || content[pos] == '=' ||
                   content[pos] == '+' || content[pos] == '?') {
            has_op = 1;
            op = content[pos];
            def = content + pos + 1;
            def_len = clen - (pos + 1);
        } else {
            exp_fail(e, "bad substitution");
            return -1;
        }
    }

    struct zb_buf val;
    zb_buf_init(&val);
    int is_set = 0;

    if (positional) {
        if (pos_index == 0) {
            zb_buf_puts(&val, e->sh->argv0 != NULL ? e->sh->argv0 : "zerox");
            is_set = 1;
        } else if (pos_index <= e->sh->pos.count) {
            zb_buf_puts(&val, e->sh->pos.items[pos_index - 1]);
            is_set = 1;
        }
    } else if (special != '\0') {
        switch (special) {
        case '?':
            zb_buf_put_i64(&val, e->sh->last_status);
            is_set = 1;
            break;
        case '$':
            zb_buf_puts(&val, "1");
            is_set = 1;
            break;
        case '#':
            zb_buf_put_i64(&val, e->sh->pos.count);
            is_set = 1;
            break;
        case '@':
        case '*':
            if (quoted && special == '@' && !has_op) {
                exp_at_quoted(e);
                zb_buf_free(&val);
                return 0;
            }
            exp_join_pos(e, &val);
            is_set = (e->sh->pos.count > 0);
            break;
        case '0':
            zb_buf_puts(&val, e->sh->argv0 != NULL ? e->sh->argv0 : "zerox");
            is_set = 1;
            break;
        default:
            is_set = 0;
            break;
        }
    } else {
        const char *v = zb_var_get(e->sh, name);
        if (v != NULL) {
            zb_buf_puts(&val, v);
            is_set = 1;
        }
    }

    if (want_len) {
        if (has_op) {
            exp_fail(e, "bad substitution");
            zb_buf_free(&val);
            return -1;
        }
        exp_number(e, is_set ? (int64_t)val.len : 0, quoted);
        zb_buf_free(&val);
        return 0;
    }

    int is_null = !is_set || (has_op == 2 && val.len == 0);
    struct zb_buf expanded_def;
    zb_buf_init(&expanded_def);
    int have_def = 0;

    if (has_op) {
        int need_def = 0;
        if (op == '-') {
            need_def = is_null;
        } else if (op == '=') {
            need_def = is_null;
        } else if (op == '+') {
            need_def = !is_null;
        } else if (op == '?') {
            if (is_null) {
                exp_fail(e, def_len > 0 ? "parameter error" : "parameter null or not set");
                zb_buf_free(&val);
                return -1;
            }
        }

        if (need_def) {
            char *d = zb_strndup(def != NULL ? def : "", def_len);
            if (d == NULL) {
                exp_fail(e, "out of memory");
                zb_buf_free(&val);
                return -1;
            }
            int rc = zb_expand_plain(e->sh, d, &expanded_def);
            kfree(d);
            if (rc != 0 || expanded_def.oom) {
                zb_buf_free(&expanded_def);
                zb_buf_free(&val);
                exp_fail(e, "expansion failed");
                return -1;
            }
            have_def = 1;
            if (op == '=') {
                if (positional || special != '\0') {
                    exp_fail(e, "cannot assign to special parameter");
                    zb_buf_free(&expanded_def);
                    zb_buf_free(&val);
                    return -1;
                }
                if (zb_var_set(e->sh, name, zb_buf_cstr(&expanded_def)) != 0) {
                    exp_fail(e, "out of memory");
                    zb_buf_free(&expanded_def);
                    zb_buf_free(&val);
                    return -1;
                }
            }
        }
    }

    if (have_def) {
        exp_value(e, zb_buf_cstr(&expanded_def), quoted);
    } else if (!(has_op && op == '+')) {
        if (has_op && (op == '-' || op == '=' || op == '?') && is_null) {
            /* only reached for '?' when non-null; '?' null returned above */
        } else if (special == '@' && quoted && !has_op) {
            /* handled above */
        } else {
            exp_value(e, zb_buf_cstr(&val), quoted);
        }
    }

    zb_buf_free(&expanded_def);
    zb_buf_free(&val);
    return e->err ? -1 : 0;
}

static void handle_dollar(struct exp_ctx *e, const char *raw, size_t n,
                          size_t *pi, int quoted)
{
    size_t i = *pi; /* at $ */
    if (i + 1 >= n) {
        exp_putc(e, '$');
        *pi = i + 1;
        return;
    }
    char c = raw[i + 1];

    if (c == '(') {
        if (i + 2 < n && raw[i + 2] == '(') {
            size_t start = i + 3;
            int ok = 0;
            size_t end = find_arith_end(raw, n, start, &ok);
            if (!ok) {
                exp_fail(e, "arithmetic syntax error");
                *pi = n;
                return;
            }
            int64_t val = 0;
            if (zb_eval_arith(e->sh, raw + start, end - start, &val) != 0) {
                e->err = 1;
                *pi = end + 2;
                return;
            }
            struct zb_buf t;
            zb_buf_init(&t);
            zb_buf_put_i64(&t, val);
            exp_value(e, zb_buf_cstr(&t), quoted);
            zb_buf_free(&t);
            *pi = end + 2;
            return;
        }
        size_t start = i + 2;
        int ok = 0;
        size_t end = find_cmdsub_end(raw, n, start, &ok);
        if (!ok) {
            exp_fail(e, "command substitution syntax error");
            *pi = n;
            return;
        }
        emit_cmdsub_value(e, raw + start, end - start, quoted);
        *pi = end + 1;
        return;
    }

    if (c == '{') {
        size_t j = i + 2;
        int depth = 1;
        size_t content_start = j;
        size_t end = n;
        int found = 0;
        while (j < n) {
            char ch = raw[j];
            if (ch == '\\' && j + 1 < n) {
                j += 2;
                continue;
            }
            if (ch == '\'') {
                j++;
                while (j < n && raw[j] != '\'') j++;
                if (j < n) j++;
                continue;
            }
            if (ch == '"') {
                j++;
                while (j < n && raw[j] != '"') {
                    if (raw[j] == '\\' && j + 1 < n) j += 2;
                    else j++;
                }
                if (j < n) j++;
                continue;
            }
            if (ch == '$' && j + 1 < n && raw[j + 1] == '{') {
                depth++;
                j += 2;
                continue;
            }
            if (ch == '}') {
                depth--;
                if (depth == 0) {
                    end = j;
                    found = 1;
                    break;
                }
            }
            j++;
        }
        if (!found) {
            exp_fail(e, "unterminated parameter expansion");
            *pi = n;
            return;
        }
        expand_param_content(e, raw, content_start, end, quoted);
        *pi = end + 1;
        return;
    }

    if (c == '?') {
        exp_number(e, e->sh->last_status, quoted);
        *pi = i + 2;
        return;
    }
    if (c == '#') {
        exp_number(e, e->sh->pos.count, quoted);
        *pi = i + 2;
        return;
    }
    if (c == '$') {
        exp_number(e, 1, quoted);
        *pi = i + 2;
        return;
    }
    if (c == '@' || c == '*') {
        if (quoted && c == '@') {
            exp_at_quoted(e);
        } else {
            struct zb_buf t;
            zb_buf_init(&t);
            exp_join_pos(e, &t);
            exp_value(e, zb_buf_cstr(&t), quoted);
            zb_buf_free(&t);
        }
        *pi = i + 2;
        return;
    }
    if (c >= '0' && c <= '9') {
        int idx = c - '0';
        if (idx == 0) {
            exp_value(e, e->sh->argv0 != NULL ? e->sh->argv0 : "zerox", quoted);
        } else if (idx <= e->sh->pos.count) {
            exp_value(e, e->sh->pos.items[idx - 1], quoted);
        }
        *pi = i + 2;
        return;
    }
    if (zb_is_name_start(c)) {
        size_t j = i + 1;
        char name[128];
        size_t nl = 0;
        while (j < n && zb_is_name_char(raw[j])) {
            if (nl + 1 < sizeof(name)) {
                name[nl++] = raw[j];
            }
            j++;
        }
        name[nl] = '\0';
        const char *v = zb_var_get(e->sh, name);
        if (v != NULL) {
            exp_value(e, v, quoted);
        }
        *pi = j;
        return;
    }

    /* Lone '$' is literal. */
    exp_putc(e, '$');
    *pi = i + 1;
}

static int expand_word(struct zbash *sh, const char *raw, int split,
                       int keep_empty, struct zb_fields *out)
{
    if (split && strcmp(raw, "\"$@\"") == 0) {
        for (int i = 0; i < sh->pos.count; i++) {
            char *copy = zb_strdup(sh->pos.items[i]);
            if (copy == NULL || zb_fields_push(out, copy) != 0) {
                console_puts("zbash: out of memory\n");
                return -1;
            }
        }
        return 0;
    }

    struct exp_ctx e;
    e.sh = sh;
    e.split = split;
    e.out = out;
    zb_buf_init(&e.cur);
    e.started = keep_empty ? 1 : 0;
    e.err = 0;

    size_t n = strlen(raw);
    size_t i = 0;
    while (i < n && !e.err) {
        char c = raw[i];
        if (c == '\'') {
            i++;
            e.started = 1;
            while (i < n && raw[i] != '\'') {
                exp_putc(&e, raw[i++]);
            }
            if (i < n) i++;
        } else if (c == '"') {
            i++;
            e.started = 1;
            while (i < n && raw[i] != '"') {
                char d = raw[i];
                if (d == '\\') {
                    if (i + 1 >= n) {
                        exp_putc(&e, '\\');
                        i++;
                        break;
                    }
                    char nx = raw[i + 1];
                    if (nx == '\n') {
                        i += 2;
                    } else if (nx == '$' || nx == '`' || nx == '"' ||
                               nx == '\\') {
                        exp_putc(&e, nx);
                        i += 2;
                    } else {
                        exp_putc(&e, '\\');
                        i++;
                    }
                    continue;
                }
                if (d == '$') {
                    handle_dollar(&e, raw, n, &i, 1);
                    continue;
                }
                exp_putc(&e, d);
                i++;
            }
            if (i < n && raw[i] == '"') {
                i++;
            }
        } else if (c == '\\') {
            i++;
            if (i < n) {
                exp_putc(&e, raw[i++]);
            }
        } else if (c == '$') {
            handle_dollar(&e, raw, n, &i, 0);
        } else {
            exp_putc(&e, c);
            i++;
        }
    }

    if (e.err) {
        zb_buf_free(&e.cur);
        return -1;
    }
    exp_finish_field(&e);
    if (e.err) {
        zb_buf_free(&e.cur);
        return -1;
    }
    if (e.cur.oom) {
        zb_buf_free(&e.cur);
        console_puts("zbash: out of memory\n");
        return -1;
    }
    zb_buf_free(&e.cur);
    return 0;
}

int zb_expand_fields(struct zbash *sh, const char *raw, int split,
                     struct zb_fields *out)
{
    return expand_word(sh, raw, split, split ? 0 : 1, out);
}

int zb_expand_plain(struct zbash *sh, const char *raw, struct zb_buf *out)
{
    struct zb_fields f;
    zb_fields_init(&f);
    if (expand_word(sh, raw, 0, 1, &f) != 0) {
        zb_fields_free(&f);
        return -1;
    }
    for (int i = 0; i < f.n; i++) {
        if (i > 0) {
            zb_buf_putc(out, ' ');
        }
        zb_buf_puts(out, f.v[i]);
    }
    zb_fields_free(&f);
    if (out->oom) {
        console_puts("zbash: out of memory\n");
        return -1;
    }
    return 0;
}
