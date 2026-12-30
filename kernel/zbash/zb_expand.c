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
static int64_t a_comma(struct arith *a);

/* Read an identifier at the current position without reporting an error. */
static int a_read_name(struct arith *a, char *name, size_t cap)
{
    a_ws(a);
    if (a->i >= a->len || !zb_is_name_start(a->s[a->i])) {
        return 0;
    }
    size_t n = 0;
    while (a->i < a->len && zb_is_name_char(a->s[a->i])) {
        if (n + 1 < cap) {
            name[n++] = a->s[a->i];
        }
        a->i++;
    }
    name[n] = '\0';
    return 1;
}

static int64_t a_var_get(struct arith *a, const char *name)
{
    const char *val = zb_var_get(a->sh, name);
    if (val == NULL) {
        if (a->sh->nounset && !a->err) {
            a->err = 1;
            console_puterrs("zbash: ");
            console_puterrs(name);
            console_puterrs(": unbound variable\n");
            a->sh->flow = ZB_FLOW_EXIT;
            a->sh->flow_level = 1;
            a->sh->flow_status = 1;
            a->sh->last_status = 1;
        }
        return 0;
    }
    if (*val == '\0') {
        return 0;
    }
    int64_t out = 0;
    if (!zb_parse_int(val, &out)) {
        a_error(a, "variable is not an integer");
        return 0;
    }
    return out;
}

static void a_var_set(struct arith *a, const char *name, int64_t value)
{
    struct zb_buf b;
    zb_buf_init(&b);
    zb_buf_put_i64(&b, value);
    if (zb_var_set(a->sh, name, zb_buf_cstr(&b)) != 0) {
        a_error(a, "out of memory");
    }
    zb_buf_free(&b);
}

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
        int64_t v = a_comma(a);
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
        int64_t value = a_var_get(a, name);
        a_ws(a);
        if (a->i + 1 < a->len && a->s[a->i] == a->s[a->i + 1] &&
            (a->s[a->i] == '+' || a->s[a->i] == '-')) {
            int64_t delta = a->s[a->i] == '+' ? 1 : -1;
            a->i += 2;
            a_var_set(a, name, value + delta);
            return value; /* postfix yields the old value */
        }
        return value;
    }

    a_error(a, "unexpected character");
    return 0;
}

static int64_t a_unary(struct arith *a)
{
    a_ws(a);
    if (a->i < a->len) {
        char c = a->s[a->i];
        if (c == '+' && a->i + 1 < a->len && a->s[a->i + 1] == '+') {
            a->i += 2;
            char name[64];
            if (!a_read_name(a, name, sizeof(name))) {
                a_error(a, "expected variable after '++'");
                return 0;
            }
            int64_t v = a_var_get(a, name) + 1;
            a_var_set(a, name, v);
            return v;
        }
        if (c == '-' && a->i + 1 < a->len && a->s[a->i + 1] == '-') {
            a->i += 2;
            char name[64];
            if (!a_read_name(a, name, sizeof(name))) {
                a_error(a, "expected variable after '--'");
                return 0;
            }
            int64_t v = a_var_get(a, name) - 1;
            a_var_set(a, name, v);
            return v;
        }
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

static int64_t a_pow(struct arith *a)
{
    int64_t base = a_unary(a);
    a_ws(a);
    if (!a->err && a->i + 1 < a->len && a->s[a->i] == '*' &&
        a->s[a->i + 1] == '*') {
        a->i += 2;
        int64_t exp = a_pow(a); /* right associative */
        if (a->err) {
            return 0;
        }
        if (exp < 0) {
            a_error(a, "exponent less than 0");
            return 0;
        }
        uint64_t result = 1;
        uint64_t b = (uint64_t)base;
        uint64_t e = (uint64_t)exp;
        while (e > 0) {
            if (e & 1u) {
                result *= b;
            }
            b *= b;
            e >>= 1;
        }
        return (int64_t)result;
    }
    return base;
}

static int64_t a_mul(struct arith *a)
{
    int64_t v = a_pow(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i >= a->len) break;
        char c = a->s[a->i];
        if (c != '*' && c != '/' && c != '%') break;
        if (c == '*' && a->i + 1 < a->len && a->s[a->i + 1] == '*') break;
        a->i++;
        int64_t r = a_pow(a);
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

static int64_t a_assign(struct arith *a)
{
    a_ws(a);
    size_t save = a->i;
    char name[64];
    if (!a_read_name(a, name, sizeof(name))) {
        a->i = save;
        return a_ternary(a);
    }
    a_ws(a);
    int op = 0; /* 1:= 2:+= 3:-= 4:*= 5:/= 6:%= 7:&= 8:^= 9:|= 10:<<= 11:>>= */
    size_t oplen = 0;
    if (a->i < a->len) {
        char c = a->s[a->i];
        if (a->i + 2 < a->len && a->s[a->i + 2] == '=' &&
            ((c == '<' && a->s[a->i + 1] == '<') ||
             (c == '>' && a->s[a->i + 1] == '>'))) {
            op = (c == '<') ? 10 : 11;
            oplen = 3;
        } else if (c == '=' &&
                   !(a->i + 1 < a->len && a->s[a->i + 1] == '=')) {
            op = 1;
            oplen = 1;
        } else if (a->i + 1 < a->len && a->s[a->i + 1] == '=') {
            switch (c) {
            case '+': op = 2; oplen = 2; break;
            case '-': op = 3; oplen = 2; break;
            case '*': op = 4; oplen = 2; break;
            case '/': op = 5; oplen = 2; break;
            case '%': op = 6; oplen = 2; break;
            case '&': op = 7; oplen = 2; break;
            case '^': op = 8; oplen = 2; break;
            case '|': op = 9; oplen = 2; break;
            default: break;
            }
        }
    }
    if (op == 0) {
        a->i = save;
        return a_ternary(a);
    }
    a->i += oplen;
    int64_t rhs = a_assign(a);
    if (a->err) {
        return 0;
    }
    int64_t old = (op == 1) ? 0 : a_var_get(a, name);
    int64_t v = rhs;
    switch (op) {
    case 1: v = rhs; break;
    case 2: v = (int64_t)((uint64_t)old + (uint64_t)rhs); break;
    case 3: v = (int64_t)((uint64_t)old - (uint64_t)rhs); break;
    case 4: v = (int64_t)((uint64_t)old * (uint64_t)rhs); break;
    case 5:
        if (rhs == 0) { a_error(a, "division by zero"); return 0; }
        v = old / rhs;
        break;
    case 6:
        if (rhs == 0) { a_error(a, "division by zero"); return 0; }
        v = old % rhs;
        break;
    case 7: v = old & rhs; break;
    case 8: v = old ^ rhs; break;
    case 9: v = old | rhs; break;
    case 10: v = (int64_t)((uint64_t)old << (unsigned)(rhs & 63)); break;
    case 11: v = (int64_t)((uint64_t)old >> (unsigned)(rhs & 63)); break;
    default: break;
    }
    a_var_set(a, name, v);
    return v;
}

static int64_t a_comma(struct arith *a)
{
    int64_t v = a_assign(a);
    for (;;) {
        a_ws(a);
        if (a->err || a->i >= a->len || a->s[a->i] != ',') {
            break;
        }
        a->i++;
        v = a_assign(a);
    }
    return v;
}

int zb_eval_arith(struct zbash *sh, const char *expr, size_t len, int64_t *out)
{
    struct arith a;
    a.sh = sh;
    a.s = expr;
    a.len = len;
    a.i = 0;
    a.err = 0;

    int64_t v = a_comma(&a);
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
    int pat;          /* pattern mode: quote glob metacharacters from quotes */
    struct zb_fields *out;
    struct zb_buf cur;
    int started;
    int err;
};

static int exp_pat_meta(char c)
{
    return c == '*' || c == '?' || c == '[' || c == ']' || c == '\\';
}

static void exp_fail(struct exp_ctx *e, const char *msg)
{
    if (!e->err) {
        e->err = 1;
        console_puts("zbash: ");
        console_puts(msg);
        console_puts("\n");
    }
}

static void exp_unbound(struct exp_ctx *e, const char *name)
{
    if (!e->err) {
        e->err = 1;
        console_puterrs("zbash: ");
        console_puterrs(name);
        console_puterrs(": unbound variable\n");
        e->sh->flow = ZB_FLOW_EXIT;
        e->sh->flow_level = 1;
        e->sh->flow_status = 1;
        e->sh->last_status = 1;
    }
}

static void exp_unbound_index(struct exp_ctx *e, int idx)
{
    struct zb_buf b;
    zb_buf_init(&b);
    zb_buf_putc(&b, '$');
    zb_buf_put_i64(&b, idx);
    exp_unbound(e, zb_buf_cstr(&b));
    zb_buf_free(&b);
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

/* Literal text produced by quotes or escapes: in pattern mode glob
 * metacharacters stay literal by escaping them for the pattern matcher. */
static void exp_putc_quoted(struct exp_ctx *e, char c)
{
    if (e->pat && exp_pat_meta(c)) {
        zb_buf_putc(&e->cur, '\\');
    }
    zb_buf_putc(&e->cur, c);
    e->started = 1;
}

static void exp_puts_quoted(struct exp_ctx *e, const char *s)
{
    if (s == NULL) {
        return;
    }
    for (size_t i = 0; s[i] != '\0'; i++) {
        exp_putc_quoted(e, s[i]);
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

static int exp_ifs_has(const char *ifs, char c)
{
    for (const char *p = ifs; *p != '\0'; p++) {
        if (*p == c) {
            return 1;
        }
    }
    return 0;
}

static int exp_ifs_is_ws(char c)
{
    return c == ' ' || c == '\t' || c == '\n';
}

static void exp_ifs_delim(struct exp_ctx *e)
{
    if (e->err) {
        return;
    }
    if (e->started || e->cur.len > 0) {
        exp_finish_field(e);
        return;
    }
    char *empty = zb_strdup("");
    if (empty == NULL || zb_fields_push(e->out, empty) != 0) {
        if (empty != NULL) {
            kfree(empty);
        }
        exp_fail(e, "out of memory");
    }
}

static void exp_unquoted_value(struct exp_ctx *e, const char *s, size_t n)
{
    const char *ifs = zb_var_get(e->sh, "IFS");
    if (ifs == NULL) {
        ifs = " \t\n";
    }
    if (!e->split || ifs[0] == '\0') {
        if (n > 0) {
            zb_buf_putn(&e->cur, s, n);
            e->started = 1;
        }
        return;
    }
    size_t i = 0;
    while (i < n && !e->err) {
        char c = s[i];
        if (!exp_ifs_has(ifs, c)) {
            zb_buf_putc(&e->cur, c);
            e->started = 1;
            i++;
            continue;
        }
        if (exp_ifs_is_ws(c)) {
            size_t j = i;
            while (j < n && exp_ifs_is_ws(s[j]) && exp_ifs_has(ifs, s[j])) {
                j++;
            }
            if (j < n && exp_ifs_has(ifs, s[j]) && !exp_ifs_is_ws(s[j])) {
                /* Whitespace adjacent to a non-whitespace delimiter belongs
                 * to that delimiter instead of splitting on its own. */
                i = j;
                continue;
            }
            if (e->started || e->cur.len > 0) {
                exp_finish_field(e);
            }
            i = j;
            continue;
        }
        exp_ifs_delim(e);
        i++;
    }
}

static void exp_value(struct exp_ctx *e, const char *s, int quoted)
{
    if (s == NULL) {
        s = "";
    }
    if (quoted) {
        if (e->pat) {
            exp_puts_quoted(e, s);
        } else {
            exp_puts(e, s);
        }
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
        if (e->pat) {
            exp_puts_quoted(e, sh->pos.items[0]);
        } else {
            exp_puts(e, sh->pos.items[0]);
        }
        e->started = 1;
        return;
    }
    if (e->pat) {
        exp_puts_quoted(e, sh->pos.items[0]);
    } else {
        exp_puts(e, sh->pos.items[0]);
    }
    e->started = 1;
    exp_finish_field(e);
    for (int i = 1; i < n - 1; i++) {
        if (!e->pat) {
            char *copy = zb_strdup(sh->pos.items[i]);
            if (copy == NULL || zb_fields_push(e->out, copy) != 0) {
                exp_fail(e, "out of memory");
                return;
            }
        } else {
            struct zb_buf t;
            zb_buf_init(&t);
            for (const char *q = sh->pos.items[i]; *q != '\0'; q++) {
                if (exp_pat_meta(*q)) zb_buf_putc(&t, '\\');
                zb_buf_putc(&t, *q);
            }
            char *copy = zb_buf_take(&t, NULL);
            if (copy == NULL || zb_fields_push(e->out, copy) != 0) {
                exp_fail(e, "out of memory");
                return;
            }
        }
    }
    if (e->pat) {
        exp_puts_quoted(e, sh->pos.items[n - 1]);
    } else {
        exp_puts(e, sh->pos.items[n - 1]);
    }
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

static int adv_expand_pat_range(struct zbash *sh, const char *raw, size_t n,
                                struct zb_buf *out)
{
    char *s = zb_strndup(raw, n);
    if (s == NULL) {
        return -1;
    }
    int rc = zb_expand_pattern(sh, s, out);
    kfree(s);
    return rc;
}

static int adv_plain_range(struct zbash *sh, const char *raw, size_t n,
                           struct zb_buf *out)
{
    char *s = zb_strndup(raw, n);
    if (s == NULL) {
        return -1;
    }
    int rc = zb_expand_plain(sh, s, out);
    kfree(s);
    return rc;
}

static int adv_eval_arith(struct zbash *sh, const char *raw, size_t n,
                          int64_t *out)
{
    if (n == 0) {
        return -1;
    }
    char *s = zb_strndup(raw, n);
    if (s == NULL) {
        return -1;
    }
    int rc = zb_eval_arith(sh, s, n, out);
    kfree(s);
    return rc;
}

static void adv_append_repl(struct zb_buf *out, const char *rep, size_t rlen,
                            const char *match, size_t mlen)
{
    for (size_t i = 0; i < rlen; i++) {
        if (rep[i] == '&') {
            zb_buf_putn(out, match, mlen);
        } else {
            zb_buf_putc(out, rep[i]);
        }
    }
}

/*
 * Handle the Bash parameter-expansion operators beyond the basic
 * `:-`/`:=`/`:+`/`:?` family:
 *   ${v: offset[:length]}   (negative offset from end, negative length)
 *   ${v#pat} ${v##pat} ${v%pat} ${v%%pat}
 *   ${v/pat/rep} ${v//pat/rep} ${v/#pat/rep} ${v/%pat/rep}  (& = match)
 *   ${v^pat} ${v^^pat} ${v,pat} ${v,,pat}
 * Pattern operands are expanded with zb_expand_pattern so quoted glob
 * metacharacters stay literal. Returns 0 on success.
 */
static int expand_advanced_param(struct exp_ctx *e, const char *content,
                                 size_t clen, size_t pos,
                                 struct zb_buf *val, int is_set, int quoted)
{
    struct zbash *sh = e->sh;
    const char *v = is_set && val->data != NULL ? val->data : "";
    size_t vlen = is_set ? val->len : 0;
    char op = content[pos];
    struct zb_buf out;
    zb_buf_init(&out);

    if (op == ':') {
        size_t start = pos + 1;
        if (start >= clen) {
            exp_fail(e, "bad substitution");
            zb_buf_free(&out);
            return -1;
        }
        int depth = 0;
        size_t colon = clen;
        for (size_t i = start; i < clen; i++) {
            char ch = content[i];
            if (ch == '\\' && i + 1 < clen) {
                i++;
                continue;
            }
            if (ch == '(') {
                depth++;
            } else if (ch == ')' && depth > 0) {
                depth--;
            } else if (ch == ':' && depth == 0) {
                colon = i;
                break;
            }
        }
        int64_t off = 0;
        int64_t len = 0;
        if (adv_eval_arith(sh, content + start, colon - start, &off) != 0) {
            exp_fail(e, "bad arithmetic in substring");
            zb_buf_free(&out);
            return -1;
        }
        int has_len = colon < clen;
        if (has_len &&
            adv_eval_arith(sh, content + colon + 1, clen - colon - 1, &len) != 0) {
            exp_fail(e, "bad arithmetic in substring length");
            zb_buf_free(&out);
            return -1;
        }
        int64_t s = off;
        if (s < 0) {
            s = (int64_t)vlen + s;
        }
        if (s >= 0) {
            if (s > (int64_t)vlen) {
                s = (int64_t)vlen;
            }
            int64_t end = (int64_t)vlen;
            if (has_len) {
                if (len < 0) {
                    end = (int64_t)vlen + len;
                } else {
                    end = s + len;
                }
            }
            if (end > (int64_t)vlen) {
                end = (int64_t)vlen;
            }
            if (end < s) {
                end = s;
            }
            if (end > s) {
                zb_buf_putn(&out, v + (size_t)s, (size_t)(end - s));
            }
        }
    } else if (op == '#' || op == '%') {
        int longest = (pos + 1 < clen && content[pos + 1] == op);
        size_t pstart = pos + (longest ? 2 : 1);
        struct zb_buf pat;
        zb_buf_init(&pat);
        if (adv_expand_pat_range(sh, content + pstart, clen - pstart, &pat) != 0) {
            zb_buf_free(&pat);
            zb_buf_free(&out);
            exp_fail(e, "bad substitution");
            return -1;
        }
        const char *pstr = zb_buf_cstr(&pat);
        size_t plen = pat.len;
        size_t k = 0;
        int found = 0;
        if (!longest) {
            for (size_t j = 0; j <= vlen; j++) {
                const char *suf = (op == '#') ? v : v + vlen - j;
                if (zb_pat_match_n(pstr, plen, suf, j, 0)) {
                    k = j;
                    found = 1;
                    break;
                }
            }
        } else {
            for (size_t j = vlen + 1; j-- > 0;) {
                const char *suf = (op == '#') ? v : v + vlen - j;
                if (zb_pat_match_n(pstr, plen, suf, j, 0)) {
                    k = j;
                    found = 1;
                    break;
                }
            }
        }
        if (op == '#') {
            if (found) {
                zb_buf_putn(&out, v + k, vlen - k);
            } else {
                zb_buf_putn(&out, v, vlen);
            }
        } else {
            if (found) {
                zb_buf_putn(&out, v, vlen - k);
            } else {
                zb_buf_putn(&out, v, vlen);
            }
        }
        zb_buf_free(&pat);
    } else if (op == '/') {
        size_t p = pos + 1;
        int all = 0;
        char anchor = 0;
        if (p < clen && content[p] == '/') {
            all = 1;
            p++;
        }
        if (p < clen && (content[p] == '#' || content[p] == '%')) {
            anchor = content[p++];
        }
        /* Find the delimiter slash between pattern and replacement while
         * skipping quoted, parenthesised and nested ${...} text. */
        size_t slash = clen;
        int pdepth = 0;
        int bdepth = 0;
        int sq = 0;
        int dq = 0;
        for (size_t i = p; i < clen; i++) {
            char ch = content[i];
            if (sq) {
                if (ch == '\'') sq = 0;
                continue;
            }
            if (dq) {
                if (ch == '\\' && i + 1 < clen) {
                    i++;
                } else if (ch == '"') {
                    dq = 0;
                } else if (ch == '$' && i + 1 < clen && content[i + 1] == '(') {
                    pdepth++;
                    i++;
                }
                continue;
            }
            if (ch == '\\' && i + 1 < clen) {
                i++;
                continue;
            }
            if (ch == '\'') {
                sq = 1;
                continue;
            }
            if (ch == '"') {
                dq = 1;
                continue;
            }
            if (ch == '$' && i + 1 < clen && content[i + 1] == '{') {
                bdepth++;
                i++;
                continue;
            }
            if (ch == '$' && i + 1 < clen && content[i + 1] == '(') {
                pdepth++;
                i++;
                continue;
            }
            if (ch == '(') {
                pdepth++;
            } else if (ch == ')' && pdepth > 0) {
                pdepth--;
            } else if (ch == '}' && bdepth > 0) {
                bdepth--;
            } else if (ch == '/' && pdepth == 0 && bdepth == 0) {
                slash = i;
                break;
            }
        }
        struct zb_buf pat;
        struct zb_buf rep;
        zb_buf_init(&pat);
        zb_buf_init(&rep);
        if (adv_expand_pat_range(sh, content + p, slash - p, &pat) != 0 ||
            adv_plain_range(sh, content + slash + 1,
                            slash < clen ? clen - slash - 1 : 0, &rep) != 0) {
            zb_buf_free(&pat);
            zb_buf_free(&rep);
            zb_buf_free(&out);
            exp_fail(e, "bad substitution");
            return -1;
        }
        const char *pstr = zb_buf_cstr(&pat);
        size_t plen = pat.len;
        const char *rstr = zb_buf_cstr(&rep);
        size_t rlen = rep.len;

        if (anchor == '#') {
            size_t k = 0;
            int found = 0;
            for (size_t j = vlen + 1; j-- > 0;) {
                if (zb_pat_match_n(pstr, plen, v, j, 0)) {
                    k = j;
                    found = 1;
                    break;
                }
            }
            if (found) {
                adv_append_repl(&out, rstr, rlen, v, k);
                zb_buf_putn(&out, v + k, vlen - k);
            } else {
                zb_buf_putn(&out, v, vlen);
            }
        } else if (anchor == '%') {
            size_t k = 0;
            int found = 0;
            for (size_t j = vlen + 1; j-- > 0;) {
                if (zb_pat_match_n(pstr, plen, v + vlen - j, j, 0)) {
                    k = j;
                    found = 1;
                    break;
                }
            }
            if (found) {
                zb_buf_putn(&out, v, vlen - k);
                adv_append_repl(&out, rstr, rlen, v + vlen - k, k);
            } else {
                zb_buf_putn(&out, v, vlen);
            }
        } else {
            size_t i = 0;
            int done = 0;
            while (i <= vlen && !done) {
                size_t match_end = (size_t)-1;
                for (size_t j = vlen + 1; j-- > i;) {
                    if (zb_pat_match_n(pstr, plen, v + i, j - i, 0)) {
                        match_end = j;
                        break;
                    }
                }
                if (match_end != (size_t)-1) {
                    zb_buf_putn(&out, v + i, match_end - i);
                    adv_append_repl(&out, rstr, rlen, v + i, match_end - i);
                    if (!all) {
                        zb_buf_putn(&out, v + match_end, vlen - match_end);
                        done = 1;
                    } else if (match_end > i) {
                        i = match_end;
                        if (i >= vlen) {
                            done = 1;
                        }
                    } else if (i < vlen) {
                        zb_buf_putc(&out, v[i]);
                        i++;
                    } else {
                        done = 1;
                    }
                } else if (i < vlen) {
                    zb_buf_putc(&out, v[i]);
                    i++;
                } else {
                    done = 1;
                }
            }
        }
        zb_buf_free(&pat);
        zb_buf_free(&rep);
    } else if (op == '^' || op == ',') {
        int all = (pos + 1 < clen && content[pos + 1] == op);
        size_t pstart = pos + (all ? 2 : 1);
        int has_pat = pstart < clen;
        struct zb_buf pat;
        zb_buf_init(&pat);
        if (has_pat &&
            adv_expand_pat_range(sh, content + pstart, clen - pstart, &pat) != 0) {
            zb_buf_free(&pat);
            zb_buf_free(&out);
            exp_fail(e, "bad substitution");
            return -1;
        }
        const char *pstr = zb_buf_cstr(&pat);
        size_t plen = pat.len;
        int touched = 0;
        for (size_t i = 0; i < vlen; i++) {
            char c = v[i];
            int matches = 1;
            if (has_pat) {
                matches = zb_pat_match_n(pstr, plen, &c, 1, 0);
            }
            char oc = c;
            if (matches && (all || !touched)) {
                touched = 1;
                if (op == '^' && c >= 'a' && c <= 'z') {
                    oc = (char)(c - 'a' + 'A');
                } else if (op == ',' && c >= 'A' && c <= 'Z') {
                    oc = (char)(c - 'A' + 'a');
                }
            }
            zb_buf_putc(&out, oc);
        }
        zb_buf_free(&pat);
    } else {
        zb_buf_free(&out);
        exp_fail(e, "bad substitution");
        return -1;
    }

    if (out.oom) {
        zb_buf_free(&out);
        exp_fail(e, "out of memory");
        return -1;
    }
    exp_value(e, zb_buf_cstr(&out), quoted);
    zb_buf_free(&out);
    return e->err ? -1 : 0;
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

    int indirect = 0;
    if (!want_len && pos < clen && content[pos] == '!') {
        indirect = 1;
        pos++;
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

    if (indirect) {
        if (pos != clen || positional || special != '\0' ||
            !zb_is_name_start(name[0])) {
            exp_fail(e, "bad substitution");
            return -1;
        }
        const char *refname = zb_var_get(e->sh, name);
        if (refname == NULL) {
            if (e->sh->nounset) {
                char iname[132];
                iname[0] = '!';
                size_t il = strlen(name);
                if (il > sizeof(iname) - 2) {
                    il = sizeof(iname) - 2;
                }
                memcpy(iname + 1, name, il);
                iname[il + 1] = '\0';
                exp_unbound(e, iname);
                return -1;
            }
            exp_value(e, "", quoted);
            return 0;
        }
        if (!zb_is_name_start(refname[0])) {
            exp_fail(e, "bad substitution");
            return -1;
        }
        for (const char *q = refname + 1; *q != '\0'; q++) {
            if (!zb_is_name_char(*q)) {
                exp_fail(e, "bad substitution");
                return -1;
            }
        }
        const char *iv = zb_var_get(e->sh, refname);
        if (iv == NULL && e->sh->nounset) {
            char iname[132];
            iname[0] = '!';
            size_t il = strlen(name);
            if (il > sizeof(iname) - 2) {
                il = sizeof(iname) - 2;
            }
            memcpy(iname + 1, name, il);
            iname[il + 1] = '\0';
            exp_unbound(e, iname);
            return -1;
        }
        exp_value(e, iv != NULL ? iv : "", quoted);
        return 0;
    }

    int has_op = 0;
    int advanced = 0;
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
        } else if (content[pos] == '#' || content[pos] == '%' ||
                   content[pos] == '/' || content[pos] == '^' ||
                   content[pos] == ',' || content[pos] == ':') {
            advanced = 1;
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
            if (quoted && special == '@' && !has_op && !advanced) {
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

    if (e->sh->nounset && !is_set && !has_op) {
        if (positional) {
            exp_unbound_index(e, pos_index);
            zb_buf_free(&val);
            return -1;
        }
        if (special == '\0') {
            exp_unbound(e, name);
            zb_buf_free(&val);
            return -1;
        }
    }

    if (want_len || advanced) {
        if ((want_len && (has_op || advanced)) || (advanced && has_op)) {
            exp_fail(e, "bad substitution");
            zb_buf_free(&val);
            return -1;
        }
        if (advanced) {
            int rc = expand_advanced_param(e, content, clen, pos, &val,
                                           is_set, quoted);
            zb_buf_free(&val);
            return rc;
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
        } else if (e->sh->nounset) {
            exp_unbound_index(e, idx);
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
        } else if (e->sh->nounset) {
            exp_unbound(e, name);
        }
        *pi = j;
        return;
    }

    /* Lone '$' is literal. */
    exp_putc(e, '$');
    *pi = i + 1;
}

static int expand_word_ex(struct zbash *sh, const char *raw, int split,
                          int keep_empty, int pat, struct zb_fields *out)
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
    e.pat = pat;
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
                exp_putc_quoted(&e, raw[i++]);
            }
            if (i < n) i++;
        } else if (c == '"') {
            i++;
            e.started = 1;
            while (i < n && raw[i] != '"') {
                char d = raw[i];
                if (d == '\\') {
                    if (i + 1 >= n) {
                        exp_putc_quoted(&e, '\\');
                        i++;
                        break;
                    }
                    char nx = raw[i + 1];
                    if (nx == '\n') {
                        i += 2;
                    } else if (nx == '$' || nx == '`' || nx == '"' ||
                               nx == '\\') {
                        exp_putc_quoted(&e, nx);
                        i += 2;
                    } else {
                        exp_putc_quoted(&e, '\\');
                        i++;
                    }
                    continue;
                }
                if (d == '$') {
                    handle_dollar(&e, raw, n, &i, 1);
                    continue;
                }
                exp_putc_quoted(&e, d);
                i++;
            }
            if (i < n && raw[i] == '"') {
                i++;
            }
        } else if (c == '\\') {
            i++;
            if (i < n) {
                exp_putc_quoted(&e, raw[i++]);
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

/* ------------------------------------------------------------------ */
/* pathname expansion (globbing) for command words and for-lists      */
/* ------------------------------------------------------------------ */

static int glob_comp_has_meta(const char *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '\\' && i + 1 < n) {
            i++;
            continue;
        }
        if (p[i] == '*' || p[i] == '?' || p[i] == '[') {
            return 1;
        }
    }
    return 0;
}

static void glob_unescape_buf(const char *p, size_t n, struct zb_buf *b)
{
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '\\' && i + 1 < n) {
            i++;
        }
        zb_buf_putc(b, p[i]);
    }
}

static int glob_unescape_str(const char *p, size_t n, char *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '\\' && i + 1 < n) {
            i++;
        }
        if (o + 1 >= cap) {
            return -1;
        }
        out[o++] = p[i];
    }
    out[o] = '\0';
    return 0;
}

static int glob_join(const char *dir, const char *name, char *out, size_t cap)
{
    size_t dl = strlen(dir);
    size_t nl = strlen(name);
    if (strcmp(dir, "/") == 0) {
        if (1 + nl + 1 > cap) {
            return -1;
        }
        out[0] = '/';
        memcpy(out + 1, name, nl + 1);
        return 0;
    }
    if (dl + 1 + nl + 1 > cap) {
        return -1;
    }
    memcpy(out, dir, dl);
    out[dl] = '/';
    memcpy(out + dl + 1, name, nl + 1);
    return 0;
}

static int glob_push(struct zb_fields *results, const char *prefix,
                     const char *name, int trailing_slash)
{
    struct zb_buf b;
    zb_buf_init(&b);
    zb_buf_puts(&b, prefix);
    zb_buf_puts(&b, name);
    if (trailing_slash) {
        zb_buf_putc(&b, '/');
    }
    if (b.oom) {
        zb_buf_free(&b);
        return -1;
    }
    char *s = zb_buf_take(&b, NULL);
    if (s == NULL || zb_fields_push(results, s) != 0) {
        if (s != NULL) {
            kfree(s);
        }
        return -1;
    }
    return 0;
}

struct glob_frame {
    char comp[ZEROS_PATH_MAX];
    char lit[ZEROS_PATH_MAX];
    char tmp[ZEROS_PATH_MAX];
    char child_fs[ZEROS_PATH_MAX];
    char child_out[ZEROS_PATH_MAX * 2];
    struct zb_fields names;
};

static int glob_walk(struct zbash *sh, const char *pat, size_t pos, size_t plen,
                     const char *fs_dir, const char *out_prefix,
                     int trailing_slash, struct zb_fields *results)
{
    while (pos < plen && pat[pos] == '/') {
        pos++;
    }
    if (pos >= plen) {
        return 0;
    }
    size_t start = pos;
    while (pos < plen && pat[pos] != '/') {
        pos++;
    }
    size_t comp_len = pos - start;
    while (pos < plen && pat[pos] == '/') {
        pos++;
    }
    int is_last = (pos >= plen);
    if (comp_len == 0 || comp_len >= ZEROS_PATH_MAX) {
        return 0;
    }

    struct glob_frame *fr = (struct glob_frame *)kmalloc(sizeof(*fr));
    if (fr == NULL) {
        return -1;
    }
    memcpy(fr->comp, pat + start, comp_len);
    fr->comp[comp_len] = '\0';
    int rc = 0;

    if (glob_comp_has_meta(fr->comp, comp_len)) {
        if (!zb_is_dir_abs(sh, fs_dir)) {
            kfree(fr);
            return 0;
        }
        zb_fields_init(&fr->names);
        if (zb_dir_list(sh, fs_dir, &fr->names) != 0) {
            zb_fields_free(&fr->names);
            kfree(fr);
            return -1;
        }
        int dot_ok = (fr->comp[0] == '.' ||
                      (fr->comp[0] == '\\' && fr->comp[1] == '.'));
        for (int i = 0; i < fr->names.n; i++) {
            const char *name = fr->names.v[i];
            if (!dot_ok && name[0] == '.') {
                continue;
            }
            if (!zb_pat_match_n(fr->comp, comp_len, name, strlen(name), 0)) {
                continue;
            }
            if (glob_join(fs_dir, name, fr->child_fs,
                          sizeof(fr->child_fs)) != 0) {
                continue;
            }
            if (is_last) {
                if (trailing_slash && !zb_is_dir_abs(sh, fr->child_fs)) {
                    continue;
                }
                if (glob_push(results, out_prefix, name,
                              trailing_slash) != 0) {
                    rc = -1;
                    break;
                }
            } else {
                if (!zb_is_dir_abs(sh, fr->child_fs)) {
                    continue;
                }
                size_t op = strlen(out_prefix);
                size_t nl = strlen(name);
                if (op + nl + 2 > sizeof(fr->child_out)) {
                    continue;
                }
                memcpy(fr->child_out, out_prefix, op);
                memcpy(fr->child_out + op, name, nl);
                fr->child_out[op + nl] = '/';
                fr->child_out[op + nl + 1] = '\0';
                rc = glob_walk(sh, pat, pos, plen, fr->child_fs,
                               fr->child_out, trailing_slash, results);
                if (rc != 0) {
                    break;
                }
            }
        }
        zb_fields_free(&fr->names);
        kfree(fr);
        return rc;
    }

    if (glob_unescape_str(fr->comp, comp_len, fr->lit,
                          sizeof(fr->lit)) != 0) {
        kfree(fr);
        return 0;
    }
    if (glob_join(fs_dir, fr->lit, fr->tmp, sizeof(fr->tmp)) != 0 ||
        zb_path_resolve(sh, fr->tmp, fr->child_fs,
                        sizeof(fr->child_fs)) != 0 ||
        zb_path_kind_abs(sh, fr->child_fs) == ZB_PATH_NONE) {
        kfree(fr);
        return 0;
    }
    if (is_last) {
        if (trailing_slash && !zb_is_dir_abs(sh, fr->child_fs)) {
            kfree(fr);
            return 0;
        }
        rc = glob_push(results, out_prefix, fr->lit, trailing_slash) != 0
                 ? -1
                 : 0;
        kfree(fr);
        return rc;
    }
    if (!zb_is_dir_abs(sh, fr->child_fs)) {
        kfree(fr);
        return 0;
    }
    size_t op = strlen(out_prefix);
    size_t ll = strlen(fr->lit);
    if (op + ll + 2 > sizeof(fr->child_out)) {
        kfree(fr);
        return 0;
    }
    memcpy(fr->child_out, out_prefix, op);
    memcpy(fr->child_out + op, fr->lit, ll);
    fr->child_out[op + ll] = '/';
    fr->child_out[op + ll + 1] = '\0';
    rc = glob_walk(sh, pat, pos, plen, fr->child_fs, fr->child_out,
                   trailing_slash, results);
    kfree(fr);
    return rc;
}

static int glob_expand_field(struct zbash *sh, const char *pat,
                             struct zb_fields *out)
{
    size_t orig_len = strlen(pat);
    if (!zb_pat_has_glob(pat)) {
        struct zb_buf b;
        zb_buf_init(&b);
        glob_unescape_buf(pat, orig_len, &b);
        if (b.oom) {
            zb_buf_free(&b);
            return -1;
        }
        char *s = zb_buf_take(&b, NULL);
        if (s == NULL || zb_fields_push(out, s) != 0) {
            if (s != NULL) {
                kfree(s);
            }
            return -1;
        }
        return 0;
    }

    int absolute = (orig_len > 0 && pat[0] == '/');
    int trailing_slash = 0;
    size_t plen = orig_len;
    while (plen > 0 && pat[plen - 1] == '/') {
        trailing_slash = 1;
        plen--;
    }

    char fs_dir[ZEROS_PATH_MAX];
    char out_prefix[ZEROS_PATH_MAX * 2];
    if (absolute) {
        memcpy(fs_dir, "/", 2);
        memcpy(out_prefix, "/", 2);
    } else {
        size_t cl = strlen(sh->cwd);
        if (cl + 1 > sizeof(fs_dir)) {
            return -1;
        }
        memcpy(fs_dir, sh->cwd, cl + 1);
        out_prefix[0] = '\0';
    }
    size_t pos = 0;
    while (pos < plen && pat[pos] == '/') {
        pos++;
    }

    struct zb_fields results;
    zb_fields_init(&results);
    int rc = 0;
    if (pos < plen) {
        rc = glob_walk(sh, pat, pos, plen, fs_dir, out_prefix,
                       trailing_slash, &results);
    }
    if (rc != 0) {
        zb_fields_free(&results);
        return -1;
    }
    if (results.n == 0) {
        struct zb_buf b;
        zb_buf_init(&b);
        glob_unescape_buf(pat, orig_len, &b);
        if (b.oom) {
            zb_buf_free(&b);
            zb_fields_free(&results);
            return -1;
        }
        char *s = zb_buf_take(&b, NULL);
        if (s == NULL || zb_fields_push(out, s) != 0) {
            if (s != NULL) {
                kfree(s);
            }
            zb_fields_free(&results);
            return -1;
        }
        zb_fields_free(&results);
        return 0;
    }
    for (int i = 0; i < results.n; i++) {
        if (zb_fields_push(out, results.v[i]) != 0) {
            for (int j = i; j < results.n; j++) {
                kfree(results.v[j]);
            }
            kfree(results.v);
            return -1;
        }
    }
    kfree(results.v);
    return 0;
}

int zb_expand_fields(struct zbash *sh, const char *raw, int split,
                     struct zb_fields *out)
{
    /* Quoted "$@" preserves each positional argument literally. */
    if (split && strcmp(raw, "\"$@\"") == 0) {
        return expand_word_ex(sh, raw, split, split ? 0 : 1, 0, out);
    }
    struct zb_fields base;
    zb_fields_init(&base);
    if (expand_word_ex(sh, raw, split, split ? 0 : 1, 1, &base) != 0) {
        zb_fields_free(&base);
        return -1;
    }
    for (int i = 0; i < base.n; i++) {
        if (glob_expand_field(sh, base.v[i], out) != 0) {
            zb_fields_free(&base);
            console_puts("zbash: out of memory\n");
            return -1;
        }
    }
    zb_fields_free(&base);
    return 0;
}

int zb_expand_plain(struct zbash *sh, const char *raw, struct zb_buf *out)
{
    struct zb_fields f;
    zb_fields_init(&f);
    if (expand_word_ex(sh, raw, 0, 1, 0, &f) != 0) {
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

int zb_expand_pattern(struct zbash *sh, const char *raw, struct zb_buf *out)
{
    struct zb_fields f;
    zb_fields_init(&f);
    if (expand_word_ex(sh, raw, 0, 1, 1, &f) != 0) {
        zb_fields_free(&f);
        return -1;
    }
    if (f.n > 0) {
        zb_buf_puts(out, f.v[0]);
    }
    zb_fields_free(&f);
    if (out->oom) {
        console_puts("zbash: out of memory\n");
        return -1;
    }
    return 0;
}
