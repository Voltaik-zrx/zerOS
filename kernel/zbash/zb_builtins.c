#include <zerox/zbash.h>
#include "zb_internal.h"
#include <zerox/console.h>
#include <zerox/kheap.h>
#include <zerox/string.h>
#include <zerox/vfs.h>

int zb_run_util(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv);

static int parse_status_arg(const char *s, int *out)
{
    int64_t v = 0;
    if (!zb_parse_int(s, &v)) {
        return -1;
    }
    *out = (int)(v & 0xff);
    return 0;
}

/* ------------------------------------------------------------------ */
/* echo / printf                                                      */
/* ------------------------------------------------------------------ */

static int echo_escape(const char *s)
{
    /* Returns 1 when \c stopped output. */
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] != '\\' || s[i + 1] == '\0') {
            console_putc(s[i]);
            continue;
        }
        i++;
        char c = s[i];
        switch (c) {
        case 'a': console_putc('\a'); break;
        case 'b': console_putc('\b'); break;
        case 'e':
        case 'E': console_putc(0x1B); break;
        case 'f': console_putc('\f'); break;
        case 'n': console_putc('\n'); break;
        case 'r': console_putc('\r'); break;
        case 't': console_putc('\t'); break;
        case 'v': console_putc('\v'); break;
        case '\\': console_putc('\\'); break;
        case '0': {
            int val = 0;
            int digits = 0;
            while (digits < 3 && s[i + 1] >= '0' && s[i + 1] <= '7') {
                val = val * 8 + (s[++i] - '0');
                digits++;
            }
            console_putc((char)val);
            break;
        }
        case 'x': {
            int val = 0;
            int digits = 0;
            while (digits < 2) {
                char h = s[i + 1];
                int d;
                if (h >= '0' && h <= '9') d = h - '0';
                else if (h >= 'a' && h <= 'f') d = h - 'a' + 10;
                else if (h >= 'A' && h <= 'F') d = h - 'A' + 10;
                else break;
                val = val * 16 + d;
                i++;
                digits++;
            }
            console_putc((char)val);
            break;
        }
        case 'c':
            return 1;
        default:
            console_putc('\\');
            console_putc(c);
            break;
        }
    }
    return 0;
}

static int b_echo(int argc, char **argv)
{
    int i = 1;
    int newline = 1;
    int escapes = 0;

    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        int ok = 1;
        for (size_t j = 1; argv[i][j] != '\0'; j++) {
            char c = argv[i][j];
            if (c != 'n' && c != 'e' && c != 'E') {
                ok = 0;
                break;
            }
        }
        if (!ok) {
            break;
        }
        for (size_t j = 1; argv[i][j] != '\0'; j++) {
            if (argv[i][j] == 'n') newline = 0;
            else if (argv[i][j] == 'e') escapes = 1;
            else if (argv[i][j] == 'E') escapes = 0;
        }
        i++;
    }

    int stop = 0;
    int first = 1;
    for (; i < argc && !stop; i++) {
        if (!first) {
            console_putc(' ');
        }
        first = 0;
        if (escapes) {
            stop = echo_escape(argv[i]);
        } else {
            console_puts(argv[i]);
        }
    }
    if (newline && !stop) {
        console_putc('\n');
    }
    return 0;
}

static void print_padded(const char *s, int width, int left, int zero)
{
    size_t len = strlen(s);
    if (width < 0) {
        width = 0;
    }
    if (left) {
        console_puts(s);
        for (int i = (int)len; i < width; i++) {
            console_putc(' ');
        }
        return;
    }
    if (zero && len > 0 && (s[0] == '-' || s[0] == '+' || s[0] == ' ')) {
        console_putc(s[0]);
        s++;
        len--;
        for (int i = (int)len + 1; i < width; i++) {
            console_putc('0');
        }
        console_puts(s);
        return;
    }
    char pad = (zero && len < (size_t)width) ? '0' : ' ';
    for (int i = (int)len; i < width; i++) {
        console_putc(pad);
    }
    console_puts(s);
}

static int printf_format(const char *fmt, int argc, char **argv, int *argi)
{
    int errors = 0;
    size_t n = strlen(fmt);
    for (size_t i = 0; i < n; i++) {
        if (fmt[i] == '\\') {
            /* Emit one escape sequence through echo_escape. */
            char tmp[8];
            size_t t = 0;
            tmp[t++] = '\\';
            size_t j = i + 1;
            if (j >= n) {
                console_putc('\\');
                continue;
            }
            tmp[t++] = fmt[j++];
            if (tmp[1] == 'x') {
                for (int k = 0; k < 2 && j < n; k++) {
                    char h = fmt[j];
                    int ishex = (h >= '0' && h <= '9') ||
                                (h >= 'a' && h <= 'f') ||
                                (h >= 'A' && h <= 'F');
                    if (!ishex) break;
                    tmp[t++] = fmt[j++];
                }
            } else if (tmp[1] >= '0' && tmp[1] <= '7') {
                for (int k = 0; k < 2 && j < n && fmt[j] >= '0' && fmt[j] <= '7'; k++) {
                    tmp[t++] = fmt[j++];
                }
            }
            tmp[t] = '\0';
            i = j - 1;
            echo_escape(tmp);
            continue;
        }
        if (fmt[i] != '%') {
            console_putc(fmt[i]);
            continue;
        }
        i++;
        if (i >= n) {
            console_putc('%');
            break;
        }
        if (fmt[i] == '%') {
            console_putc('%');
            continue;
        }

        int left = 0;
        int zero = 0;
        int plus = 0;
        int space = 0;
        while (i < n && (fmt[i] == '-' || fmt[i] == '0' ||
                         fmt[i] == '+' || fmt[i] == ' ')) {
            if (fmt[i] == '-') left = 1;
            else if (fmt[i] == '0') zero = 1;
            else if (fmt[i] == '+') plus = 1;
            else if (fmt[i] == ' ') space = 1;
            i++;
        }
        int width = 0;
        while (i < n && fmt[i] >= '0' && fmt[i] <= '9') {
            width = width * 10 + (fmt[i] - '0');
            i++;
        }
        /* Ignore precision/length modifiers (basic formatting only). */
        if (i < n && fmt[i] == '.') {
            i++;
            while (i < n && fmt[i] >= '0' && fmt[i] <= '9') i++;
        }
        while (i < n && (fmt[i] == 'l' || fmt[i] == 'h' || fmt[i] == 'z')) {
            i++;
        }
        if (i >= n) {
            console_putc('%');
            break;
        }

        char conv = fmt[i];
        const char *arg = (*argi < argc) ? argv[*argi] : NULL;
        if (arg == NULL) {
            arg = "";
        }

        if (conv == 's') {
            if (*argi < argc) (*argi)++;
            print_padded(arg, width, left, 0);
        } else if (conv == 'c') {
            if (*argi < argc) (*argi)++;
            char tmp[2];
            tmp[0] = arg[0];
            tmp[1] = '\0';
            print_padded(tmp, width, left, 0);
        } else if (conv == 'd' || conv == 'i' || conv == 'u' ||
                   conv == 'x' || conv == 'X' || conv == 'o') {
            int64_t v = 0;
            if (*argi < argc) {
                if (arg[0] == '\0') {
                    v = 0;
                } else if (!zb_parse_int(arg, &v)) {
                    console_puterrs("zbash: printf: ");
                    console_puterrs(arg);
                    console_puterrs(": invalid number\n");
                    errors = 1;
                    v = 0;
                }
                (*argi)++;
            }
            struct zb_buf b;
            zb_buf_init(&b);
            if (conv == 'd' || conv == 'i') {
                if (v >= 0 && plus) zb_buf_putc(&b, '+');
                else if (v >= 0 && space) zb_buf_putc(&b, ' ');
                zb_buf_put_i64(&b, v);
            } else {
                unsigned base = 10;
                int upper = 0;
                if (conv == 'x' || conv == 'X') {
                    base = 16;
                    upper = (conv == 'X');
                } else if (conv == 'o') {
                    base = 8;
                }
                zb_buf_put_u64(&b, (uint64_t)v, base, upper);
            }
            print_padded(zb_buf_cstr(&b), width, left, zero);
            zb_buf_free(&b);
        } else if (conv == 'b') {
            if (*argi < argc) (*argi)++;
            if (echo_escape(arg)) {
                return errors ? 1 : 0;
            }
        } else {
            console_putc('%');
            console_putc(conv);
        }
    }
    return errors;
}

static int b_printf(int argc, char **argv)
{
    if (argc < 2) {
        console_puterrs("bash: printf: usage: printf format [arguments]\n");
        return 2;
    }
    int errors = 0;
    int argi = 2;
    for (;;) {
        int before = argi;
        errors |= printf_format(argv[1], argc, argv, &argi);
        if (argi >= argc) {
            break;
        }
        if (argi == before) {
            break; /* no conversions, avoid an infinite loop */
        }
    }
    return errors;
}

/* ------------------------------------------------------------------ */
/* test / [                                                           */
/* ------------------------------------------------------------------ */

struct tparser {
    struct zbash *sh;
    int argc;
    char **argv;
    int i;
    int err;
};

static int t_or(struct tparser *t);

static int t_primary(struct tparser *t)
{
    if (t->i >= t->argc) {
        t->err = 1;
        return 0;
    }
    if (strcmp(t->argv[t->i], "(") == 0) {
        t->i++;
        int v = t_or(t);
        if (t->i >= t->argc || strcmp(t->argv[t->i], ")") != 0) {
            t->err = 1;
            return 0;
        }
        t->i++;
        return v;
    }

    /* binary operators: op is at i+1 */
    if (t->i + 2 < t->argc) {
        const char *a = t->argv[t->i];
        const char *op = t->argv[t->i + 1];
        const char *b = t->argv[t->i + 2];
        int is_cmp = 0;
        int res = 0;
        if (strcmp(op, "=") == 0 || strcmp(op, "==") == 0) {
            is_cmp = 1; res = (strcmp(a, b) == 0);
        } else if (strcmp(op, "!=") == 0) {
            is_cmp = 1; res = (strcmp(a, b) != 0);
        } else if (strcmp(op, "-eq") == 0 || strcmp(op, "-ne") == 0 ||
                   strcmp(op, "-lt") == 0 || strcmp(op, "-le") == 0 ||
                   strcmp(op, "-gt") == 0 || strcmp(op, "-ge") == 0) {
            int64_t x, y;
            if (!zb_parse_int(a, &x) || !zb_parse_int(b, &y)) {
                t->err = 1;
                return 0;
            }
            is_cmp = 1;
            if (strcmp(op, "-eq") == 0) res = (x == y);
            else if (strcmp(op, "-ne") == 0) res = (x != y);
            else if (strcmp(op, "-lt") == 0) res = (x < y);
            else if (strcmp(op, "-le") == 0) res = (x <= y);
            else if (strcmp(op, "-gt") == 0) res = (x > y);
            else res = (x >= y);
        }
        if (is_cmp) {
            t->i += 3;
            return res;
        }
    }

    /* unary operators with one operand */
    if (t->i + 1 < t->argc) {
        const char *op = t->argv[t->i];
        const char *a = t->argv[t->i + 1];
        int is_unary = 0;
        int res = 0;
        if (strcmp(op, "-z") == 0) {
            is_unary = 1; res = (a[0] == '\0');
        } else if (strcmp(op, "-n") == 0) {
            is_unary = 1; res = (a[0] != '\0');
        } else if (strcmp(op, "-e") == 0 || strcmp(op, "-f") == 0 ||
                   strcmp(op, "-r") == 0) {
            is_unary = 1;
            int is_dir = 0;
            res = zb_input_exists(t->sh, a, &is_dir) && !is_dir;
        } else if (strcmp(op, "-d") == 0) {
            is_unary = 1;
            int is_dir = 0;
            res = zb_input_exists(t->sh, a, &is_dir) && is_dir;
        }
        if (is_unary) {
            t->i += 2;
            return res;
        }
    }

    /* single argument: true when non-empty */
    const char *a = t->argv[t->i++];
    return a[0] != '\0';
}

static int t_not(struct tparser *t)
{
    if (t->i < t->argc && strcmp(t->argv[t->i], "!") == 0) {
        t->i++;
        return !t_not(t);
    }
    return t_primary(t);
}

static int t_and(struct tparser *t)
{
    int v = t_not(t);
    while (!t->err && t->i < t->argc && strcmp(t->argv[t->i], "-a") == 0) {
        t->i++;
        int r = t_not(t);
        v = (v && r);
    }
    return v;
}

static int t_or(struct tparser *t)
{
    int v = t_and(t);
    while (!t->err && t->i < t->argc && strcmp(t->argv[t->i], "-o") == 0) {
        t->i++;
        int r = t_and(t);
        v = (v || r);
    }
    return v;
}

static int b_test(struct zbash *sh, int argc, char **argv, int bracket)
{
    struct tparser t;
    t.sh = sh;
    t.argc = argc;
    t.argv = argv;
    t.i = 1;
    t.err = 0;

    if (bracket) {
        if (argc < 2 || strcmp(argv[argc - 1], "]") != 0) {
            console_puterrs("bash: [: missing `]'\n");
            return 2;
        }
        t.argc = argc - 1;
    }
    if (t.i >= t.argc) {
        return 1;
    }
    int v = t_or(&t);
    if (t.err || t.i != t.argc) {
        console_puterrs("bash: test: syntax error\n");
        return 2;
    }
    return v ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* variables / environment                                            */
/* ------------------------------------------------------------------ */

static int b_set_print_options(struct zbash *sh)
{
    console_puts("errexit ");
    console_puts(sh->errexit ? "on\n" : "off\n");
    console_puts("nounset ");
    console_puts(sh->nounset ? "on\n" : "off\n");
    console_puts("pipefail ");
    console_puts(sh->pipefail ? "on\n" : "off\n");
    return 0;
}

static int b_set_option(struct zbash *sh, const char *name, int on)
{
    if (strcmp(name, "pipefail") == 0) {
        sh->pipefail = on;
        return 0;
    }
    if (strcmp(name, "errexit") == 0) {
        sh->errexit = on;
        return 0;
    }
    if (strcmp(name, "nounset") == 0) {
        sh->nounset = on;
        return 0;
    }
    console_puterrs("bash: set: unsupported option: ");
    console_puterrs(name);
    console_puterrs("\n");
    return 2;
}

static int b_set(struct zbash *sh, int argc, char **argv)
{
    if (argc == 1) {
        for (struct zb_var *v = sh->vars; v != NULL; v = v->next) {
            console_puts(v->name);
            console_putc('=');
            console_puts(v->value);
            console_putc('\n');
        }
        return 0;
    }
    int i = 1;
    int saw_dashdash = 0;
    while (i < argc) {
        const char *arg = argv[i];
        if (arg[0] != '-' && arg[0] != '+') {
            break;
        }
        if (arg[1] == '\0') {
            break;
        }
        if (strcmp(arg, "--") == 0) {
            i++;
            saw_dashdash = 1;
            break;
        }
        int on = arg[0] == '-';
        if (strcmp(arg, "-o") == 0 || strcmp(arg, "+o") == 0) {
            if (i + 1 >= argc) {
                return b_set_print_options(sh);
            }
            i++;
            int rc = b_set_option(sh, argv[i], on);
            if (rc != 0) {
                return rc;
            }
            i++;
            continue;
        }
        for (int j = 1; arg[j] != '\0'; j++) {
            char c = arg[j];
            if (c == 'e') {
                sh->errexit = on;
            } else if (c == 'u') {
                sh->nounset = on;
            } else if (c == 'o') {
                if (arg[j + 1] != '\0' || i + 1 >= argc) {
                    console_puterrs("bash: set: unsupported option: ");
                    console_puterrs(arg);
                    console_puterrs("\n");
                    return 2;
                }
                i++;
                int rc = b_set_option(sh, argv[i], on);
                if (rc != 0) {
                    return rc;
                }
            } else {
                console_puterrs("bash: set: unsupported option: ");
                char tmp[3] = { arg[0], c, '\0' };
                console_puterrs(tmp);
                console_puterrs("\n");
                return 2;
            }
        }
        i++;
    }
    if (i < argc || saw_dashdash) {
        if (zb_pos_set(sh, argc - i, i < argc ? &argv[i] : NULL) != 0) {
            console_puterrs("bash: set: out of memory\n");
            return 1;
        }
    }
    return 0;
}

static int b_unset(struct zbash *sh, int argc, char **argv)
{
    int status = 0;
    int i = 1;
    if (i < argc && strcmp(argv[i], "-v") == 0) {
        i++;
    }
    for (; i < argc; i++) {
        if (!zb_is_name_start(argv[i][0])) {
            console_puterrs("bash: unset: not a valid identifier: ");
            console_puterrs(argv[i]);
            console_puterrc('\n');
            status = 1;
            continue;
        }
        zb_var_unset(sh, argv[i]);
    }
    return status;
}

static int b_export(struct zbash *sh, int argc, char **argv)
{
    if (argc == 1) {
        for (struct zb_var *v = sh->vars; v != NULL; v = v->next) {
            console_puts(v->name);
            console_putc('=');
            console_puts(v->value);
            console_putc('\n');
        }
        return 0;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *eq = NULL;
        for (size_t j = 0; arg[j] != '\0'; j++) {
            if (arg[j] == '=') {
                eq = arg + j;
                break;
            }
        }
        size_t nlen = eq ? (size_t)(eq - arg) : strlen(arg);
        if (nlen == 0 || nlen >= 128 || !zb_is_name_start(arg[0])) {
            status = 1;
            continue;
        }
        char name[128];
        memcpy(name, arg, nlen);
        name[nlen] = '\0';
        int ok = 1;
        for (size_t j = 1; j < nlen; j++) {
            if (!zb_is_name_char(name[j])) {
                ok = 0;
                break;
            }
        }
        if (!ok) {
            status = 1;
            continue;
        }
        if (eq != NULL) {
            if (zb_var_set(sh, name, eq + 1) != 0) {
                console_puterrs("bash: export: out of memory\n");
                return 1;
            }
        }
    }
    return status;
}

static int read_ifs_has(const char *ifs, char c)
{
    for (const char *p = ifs; *p != '\0'; p++) {
        if (*p == c) {
            return 1;
        }
    }
    return 0;
}

static int read_ifs_is_ws(char c)
{
    return c == ' ' || c == '\t' || c == '\n';
}

static int b_read(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    int i = 1;
    int raw = 0;
    const char *prompt = NULL;
    while (i < argc) {
        if (strcmp(argv[i], "-r") == 0) {
            raw = 1;
            i++;
        } else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            prompt = argv[i + 1];
            i += 2;
        } else if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else {
            break;
        }
    }
    if (prompt != NULL) {
        console_puts(prompt);
    }

    struct zb_buf line;
    zb_buf_init(&line);
    if (ctx == NULL || ctx->in == NULL) {
        if (sh->input_fn == NULL) {
            zb_buf_free(&line);
            return 1;
        }
        char tmp[256];
        int n = sh->input_fn(sh->input_ud, tmp, sizeof(tmp));
        if (n < 0) {
            zb_buf_free(&line);
            return 1;
        }
        if (n > (int)sizeof(tmp) - 1) {
            n = (int)sizeof(tmp) - 1;
        }
        for (int k = 0; k < n; k++) {
            zb_buf_putc(&line, tmp[k]);
        }
    } else {
        while (ctx->in_pos < ctx->in_len) {
            char c = ctx->in[ctx->in_pos++];
            if (c == '\n') {
                break;
            }
            if (c == '\\' && !raw && ctx->in_pos < ctx->in_len) {
                char nx = ctx->in[ctx->in_pos];
                if (nx == '\n') {
                    ctx->in_pos++;
                    continue;
                }
                zb_buf_putc(&line, ctx->in[ctx->in_pos++]);
                continue;
            }
            zb_buf_putc(&line, c);
        }
    }
    if (line.oom) {
        zb_buf_free(&line);
        return 1;
    }
    if (line.len > 0 && line.data[line.len - 1] == '\r') {
        line.len--;
        line.data[line.len] = '\0';
    }
    const char *text = zb_buf_cstr(&line);

    int nnames = argc - i;
    if (nnames <= 0) {
        if (zb_var_set(sh, "REPLY", text) != 0) {
            zb_buf_free(&line);
            return 1;
        }
        zb_buf_free(&line);
        return 0;
    }

    size_t pos = 0;
    const char *ifs = zb_var_get(sh, "IFS");
    if (ifs == NULL) {
        ifs = " \t\n";
    }
    int status = 0;
    for (int k = 0; k < nnames; k++) {
        const char *name = argv[i + k];
        if (!zb_is_name_start(name[0])) {
            status = 1;
            continue;
        }
        const char *val = "";
        char *owned = NULL;
        size_t tlen = strlen(text);
        if (ifs[0] == '\0') {
            if (k == 0) {
                owned = zb_strndup(text, tlen);
                pos = tlen;
            } else {
                owned = zb_strdup("");
            }
        } else if (k == nnames - 1) {
            while (pos < tlen && read_ifs_is_ws(text[pos]) &&
                   read_ifs_has(ifs, text[pos])) {
                pos++;
            }
            size_t start = pos;
            size_t end = tlen;
            while (end > start && read_ifs_is_ws(text[end - 1]) &&
                   read_ifs_has(ifs, text[end - 1])) {
                end--;
            }
            owned = zb_strndup(text + start, end - start);
        } else {
            while (pos < tlen && read_ifs_is_ws(text[pos]) &&
                   read_ifs_has(ifs, text[pos])) {
                pos++;
            }
            if (pos < tlen && read_ifs_has(ifs, text[pos]) &&
                !read_ifs_is_ws(text[pos])) {
                pos++;
                while (pos < tlen && read_ifs_is_ws(text[pos]) &&
                       read_ifs_has(ifs, text[pos])) {
                    pos++;
                }
                owned = zb_strndup(text, 0);
            } else {
                size_t start = pos;
                while (pos < tlen && !read_ifs_has(ifs, text[pos])) {
                    pos++;
                }
                owned = zb_strndup(text + start, pos - start);
                if (pos < tlen) {
                    while (pos < tlen && read_ifs_is_ws(text[pos]) &&
                           read_ifs_has(ifs, text[pos])) {
                        pos++;
                    }
                    if (pos < tlen && read_ifs_has(ifs, text[pos]) &&
                        !read_ifs_is_ws(text[pos])) {
                        pos++;
                        while (pos < tlen && read_ifs_is_ws(text[pos]) &&
                               read_ifs_has(ifs, text[pos])) {
                            pos++;
                        }
                    }
                }
            }
        }
        if (owned == NULL) {
            zb_buf_free(&line);
            return 1;
        }
        val = owned;
        if (zb_var_set(sh, name, val) != 0) {
            status = 1;
        }
        kfree(owned);
    }
    zb_buf_free(&line);
    return status;
}

static int b_shift(struct zbash *sh, int argc, char **argv)
{
    int n = 1;
    if (argc > 1) {
        int64_t v;
        if (!zb_parse_int(argv[1], &v) || v < 0) {
            console_puterrs("bash: shift: numeric argument required\n");
            return 1;
        }
        n = (int)v;
        if (n > sh->pos.count) {
            return 1;
        }
    }
    if (n == 0) {
        return 0;
    }
    if (n > sh->pos.count) {
        return 1;
    }
    for (int i = 0; i < n; i++) {
        kfree(sh->pos.items[i]);
    }
    sh->pos.count -= n;
    if (sh->pos.count > 0) {
        memmove(sh->pos.items, sh->pos.items + n,
                (size_t)sh->pos.count * sizeof(char *));
    } else {
        kfree(sh->pos.items);
        sh->pos.items = NULL;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* control flow / functions                                           */
/* ------------------------------------------------------------------ */

static int b_exit(struct zbash *sh, int argc, char **argv)
{
    int st = sh->last_status;
    if (argc > 1) {
        if (parse_status_arg(argv[1], &st) != 0) {
            console_puterrs("bash: exit: numeric argument required\n");
            st = 2;
        }
    }
    sh->flow = ZB_FLOW_EXIT;
    sh->flow_level = 1;
    sh->flow_status = st;
    sh->last_status = st;
    return st;
}

static int b_return(struct zbash *sh, int argc, char **argv)
{
    if (sh->function_depth == 0 && sh->source_depth == 0) {
        console_puterrs("bash: return: can only `return' from a function or sourced script\n");
        return 1;
    }
    int st = sh->last_status;
    if (argc > 1) {
        if (parse_status_arg(argv[1], &st) != 0) {
            console_puterrs("bash: return: numeric argument required\n");
            st = 2;
        }
    }
    sh->flow = ZB_FLOW_RETURN;
    sh->flow_level = 1;
    sh->flow_status = st;
    sh->last_status = st;
    return st;
}

static int b_break_continue(struct zbash *sh, int argc, char **argv, int flow)
{
    int level = 1;
    if (argc > 1) {
        int64_t v;
        if (!zb_parse_int(argv[1], &v) || v < 1) {
            console_puterrs("bash: break/continue: positive numeric argument required\n");
            return 1;
        }
        level = (int)v;
    }
    sh->flow = flow;
    sh->flow_level = level;
    sh->flow_status = 0;
    sh->last_status = 0;
    return 0;
}

static int b_local(struct zbash *sh, int argc, char **argv)
{
    if (sh->frame == NULL) {
        console_puterrs("bash: local: can only be used in a function\n");
        return 1;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *eq = NULL;
        for (size_t j = 0; arg[j] != '\0'; j++) {
            if (arg[j] == '=') {
                eq = arg + j;
                break;
            }
        }
        size_t nlen = eq ? (size_t)(eq - arg) : strlen(arg);
        if (nlen == 0 || nlen >= 128 || !zb_is_name_start(arg[0])) {
            status = 1;
            continue;
        }
        char name[128];
        memcpy(name, arg, nlen);
        name[nlen] = '\0';
        const char *val = eq != NULL ? eq + 1 : "";
        if (zb_local_set(sh, name, val) != 0) {
            console_puterrs("bash: local: out of memory\n");
            return 1;
        }
    }
    return status;
}

static int b_eval(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    if (argc <= 1) {
        return 0;
    }
    struct zb_buf src;
    zb_buf_init(&src);
    for (int i = 1; i < argc; i++) {
        if (i > 1) zb_buf_putc(&src, ' ');
        zb_buf_puts(&src, argv[i]);
    }
    if (src.oom) {
        zb_buf_free(&src);
        console_puterrs("bash: eval: out of memory\n");
        return 1;
    }
    int rc = zb_eval_ctx(sh, zb_buf_cstr(&src), ctx, NULL);
    zb_buf_free(&src);
    if (rc == ZBASH_INCOMPLETE) {
        console_puterrs("bash: eval: unexpected end of input\n");
        sh->last_status = 2;
        return 2;
    }
    if (rc != ZBASH_OK) {
        return 2;
    }
    return sh->last_status;
}

static int b_source(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    if (argc < 2) {
        console_puterrs("bash: source: filename argument required\n");
        return 2;
    }
    char *src = NULL;
    size_t src_len = 0;
    int is_dir = 0;
    int frc = zb_input_read(sh, argv[1], &src, &src_len, &is_dir);
    if (frc != 0) {
        console_puterrs("bash: ");
        console_puterrs(argv[1]);
        if (frc == -2) {
            console_puterrs(": Is a directory\n");
        } else if (frc == -3) {
            console_puterrs(": out of memory\n");
        } else {
            console_puterrs(": No such file\n");
        }
        return 1;
    }
    (void)src_len;
    sh->source_depth++;
    int rc = zb_eval_ctx(sh, src, ctx, NULL);
    int st = sh->last_status;
    if (sh->flow == ZB_FLOW_RETURN) {
        st = sh->flow_status;
        zb_clear_flow(sh);
    }
    if (rc == ZBASH_INCOMPLETE) {
        console_puterrs("bash: source: unexpected end of input\n");
        st = 2;
    } else if (rc != ZBASH_OK) {
        st = 2;
    }
    sh->source_depth--;
    kfree(src);
    sh->last_status = st & 0xff;
    return st & 0xff;
}

/* ------------------------------------------------------------------ */
/* current directory: cd / pwd                                        */
/* ------------------------------------------------------------------ */

static int b_pwd(struct zbash *sh, int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-P") != 0 && strcmp(argv[i], "-L") != 0) {
            console_puterrs("bash: pwd: invalid option: ");
            console_puterrs(argv[i]);
            console_puterrc('\n');
            return 2;
        }
    }
    console_puts(sh->cwd[0] != '\0' ? sh->cwd : "/");
    console_putc('\n');
    return 0;
}

static int b_cd(struct zbash *sh, int argc, char **argv)
{
    int i = 1;
    if (i < argc && strcmp(argv[i], "--") == 0) {
        i++;
    }
    if (argc - i > 1) {
        console_puterrs("bash: cd: too many arguments\n");
        return 1;
    }

    const char *target;
    int print_new = 0;

    if (i >= argc) {
        const char *home = zb_var_get(sh, "HOME");
        target = (home != NULL && home[0] != '\0') ? home : "/";
    } else if (strcmp(argv[i], "-") == 0) {
        const char *old = zb_var_get(sh, "OLDPWD");
        if (old == NULL || old[0] == '\0') {
            console_puterrs("bash: cd: OLDPWD not set\n");
            return 1;
        }
        target = old;
        print_new = 1;
    } else {
        target = argv[i];
    }

    char resolved[ZEROS_PATH_MAX];
    if (zb_path_resolve(sh, target, resolved, sizeof(resolved)) != 0) {
        console_puterrs("bash: cd: ");
        console_puterrs(target);
        console_puterrs(": File name too long\n");
        return 1;
    }

    enum zb_path_kind kind = zb_path_kind_abs(sh, resolved);
    if (kind == ZB_PATH_NONE) {
        console_puterrs("bash: cd: ");
        console_puterrs(target);
        console_puterrs(": No such file or directory\n");
        return 1;
    }
    if (kind != ZB_PATH_RAM_DIR && kind != ZB_PATH_VFS_DIR) {
        console_puterrs("bash: cd: ");
        console_puterrs(target);
        console_puterrs(": Not a directory\n");
        return 1;
    }

    char oldcwd[ZEROS_PATH_MAX];
    size_t olen = strlen(sh->cwd);
    if (olen >= sizeof(oldcwd)) {
        olen = sizeof(oldcwd) - 1;
    }
    memcpy(oldcwd, sh->cwd, olen);
    oldcwd[olen] = '\0';

    size_t rlen = strlen(resolved);
    memcpy(sh->cwd, resolved, rlen + 1);
    (void)zb_var_set(sh, "OLDPWD", oldcwd);
    (void)zb_var_set(sh, "PWD", sh->cwd);

    if (print_new) {
        console_puts(sh->cwd);
        console_putc('\n');
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* RAM/VFS filesystem commands: mkdir / rmdir / rm / touch            */
/* ------------------------------------------------------------------ */

static const char *fs_error_text(int rc)
{
    switch (rc) {
    case ZB_FS_ERR_NOTFOUND: return "No such file or directory";
    case ZB_FS_ERR_EXISTS: return "File exists";
    case ZB_FS_ERR_ISDIR: return "Is a directory";
    case ZB_FS_ERR_NOTDIR: return "Not a directory";
    case ZB_FS_ERR_NOTEMPTY: return "Directory not empty";
    case ZB_FS_ERR_ROFS: return "Read-only file system";
    case ZB_FS_ERR_NOMEM: return "out of memory";
    case ZB_FS_ERR_NEED_R: return "omitting directory";
    case ZB_FS_ERR_SAME: return "are the same file";
    default: return "Invalid argument";
    }
}

static void fs_report(const char *prefix, const char *arg, int rc)
{
    console_puterrs(prefix);
    console_puterrc('\'');
    console_puterrs(arg);
    console_puterrs("': ");
    console_puterrs(fs_error_text(rc));
    console_puterrc('\n');
}

static int b_mkdir(struct zbash *sh, int argc, char **argv)
{
    int parents = 0;
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        for (size_t j = 1; argv[i][j] != '\0'; j++) {
            char c = argv[i][j];
            if (c == 'p') {
                parents = 1;
            } else {
                console_puterrs("mkdir: invalid option: -");
                console_puterrc(c);
                console_puterrc('\n');
                return 1;
            }
        }
        i++;
    }
    if (i >= argc) {
        console_puterrs("mkdir: missing operand\n");
        return 1;
    }
    int status = 0;
    for (; i < argc; i++) {
        int rc = zb_mkdir(sh, argv[i], parents);
        if (rc != ZB_FS_OK) {
            fs_report("mkdir: cannot create directory ", argv[i], rc);
            status = 1;
        }
    }
    return status;
}

static int b_rmdir(struct zbash *sh, int argc, char **argv)
{
    int i = 1;
    if (i < argc && strcmp(argv[i], "--") == 0) {
        i++;
    }
    if (i >= argc) {
        console_puterrs("rmdir: missing operand\n");
        return 1;
    }
    int status = 0;
    for (; i < argc; i++) {
        int rc = zb_rmdir(sh, argv[i]);
        if (rc != ZB_FS_OK) {
            fs_report("rmdir: failed to remove ", argv[i], rc);
            status = 1;
        }
    }
    return status;
}

static int b_rm(struct zbash *sh, int argc, char **argv)
{
    int recursive = 0;
    int force = 0;
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        for (size_t j = 1; argv[i][j] != '\0'; j++) {
            char c = argv[i][j];
            if (c == 'r' || c == 'R') {
                recursive = 1;
            } else if (c == 'f') {
                force = 1;
            } else {
                console_puterrs("rm: invalid option: -");
                console_puterrc(c);
                console_puterrc('\n');
                return 1;
            }
        }
        i++;
    }
    if (i >= argc) {
        if (!force) {
            console_puterrs("rm: missing operand\n");
            return 1;
        }
        return 0;
    }
    int status = 0;
    for (; i < argc; i++) {
        int rc = zb_rm(sh, argv[i], recursive);
        if (rc == ZB_FS_ERR_NOTFOUND && force) {
            continue;
        }
        if (rc != ZB_FS_OK) {
            fs_report("rm: cannot remove ", argv[i], rc);
            status = 1;
        }
    }
    return status;
}

static int b_touch(struct zbash *sh, int argc, char **argv)
{
    int i = 1;
    if (i < argc && strcmp(argv[i], "--") == 0) {
        i++;
    }
    if (i >= argc) {
        console_puterrs("touch: missing operand\n");
        return 1;
    }
    int status = 0;
    for (; i < argc; i++) {
        int rc = zb_touch(sh, argv[i]);
        if (rc != ZB_FS_OK) {
            fs_report("touch: cannot touch ", argv[i], rc);
            status = 1;
        }
    }
    return status;
}

static int b_cp(struct zbash *sh, int argc, char **argv)
{
    int recursive = 0;
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        for (size_t j = 1; argv[i][j] != '\0'; j++) {
            char c = argv[i][j];
            if (c == 'r' || c == 'R') {
                recursive = 1;
            } else {
                console_puterrs("cp: invalid option: -");
                console_puterrc(c);
                console_puterrc('\n');
                return 1;
            }
        }
        i++;
    }
    if (argc - i < 2) {
        console_puterrs("cp: missing destination file operand\n");
        return 1;
    }
    const char *dst = argv[argc - 1];
    char dpath[ZEROS_PATH_MAX];
    int dst_ok = zb_path_resolve(sh, dst, dpath, sizeof(dpath)) == 0;
    enum zb_path_kind dkind = dst_ok ? zb_path_kind_abs(sh, dpath)
                                     : ZB_PATH_NONE;
    int dst_is_dir = (dkind == ZB_PATH_RAM_DIR || dkind == ZB_PATH_VFS_DIR);
    int nsrc = argc - i - 1;
    if (nsrc > 1 && !dst_is_dir) {
        console_puterrs("cp: target '");
        console_puterrs(dst);
        console_puterrs("' is not a directory\n");
        return 1;
    }
    int status = 0;
    for (int k = i; k < argc - 1; k++) {
        const char *src = argv[k];
        int rc = zb_cp(sh, src, dst, recursive);
        if (rc == ZB_FS_OK) {
            continue;
        }
        status = 1;
        if (rc == ZB_FS_ERR_NOTFOUND) {
            console_puterrs("cp: cannot stat '");
            console_puterrs(src);
            console_puterrs("': No such file or directory\n");
        } else if (rc == ZB_FS_ERR_NEED_R) {
            console_puterrs("cp: -r not specified; omitting directory '");
            console_puterrs(src);
            console_puterrs("'\n");
        } else if (rc == ZB_FS_ERR_SAME) {
            console_puterrs("cp: '");
            console_puterrs(src);
            console_puterrs("' and '");
            console_puterrs(dst);
            console_puterrs("' are the same file\n");
        } else {
            console_puterrs("cp: cannot copy '");
            console_puterrs(src);
            console_puterrs("' to '");
            console_puterrs(dst);
            console_puterrs("': ");
            console_puterrs(fs_error_text(rc));
            console_puterrc('\n');
        }
    }
    return status;
}

static int b_mv(struct zbash *sh, int argc, char **argv)
{
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        console_puterrs("mv: invalid option: -");
        console_puterrc(argv[i][1]);
        console_puterrc('\n');
        return 1;
    }
    if (argc - i < 2) {
        console_puterrs("mv: missing destination file operand\n");
        return 1;
    }
    const char *dst = argv[argc - 1];
    char dpath[ZEROS_PATH_MAX];
    int dst_ok = zb_path_resolve(sh, dst, dpath, sizeof(dpath)) == 0;
    enum zb_path_kind dkind = dst_ok ? zb_path_kind_abs(sh, dpath)
                                     : ZB_PATH_NONE;
    int dst_is_dir = (dkind == ZB_PATH_RAM_DIR || dkind == ZB_PATH_VFS_DIR);
    int nsrc = argc - i - 1;
    if (nsrc > 1 && !dst_is_dir) {
        console_puterrs("mv: target '");
        console_puterrs(dst);
        console_puterrs("' is not a directory\n");
        return 1;
    }
    int status = 0;
    for (int k = i; k < argc - 1; k++) {
        const char *src = argv[k];
        int rc = zb_mv(sh, src, dst);
        if (rc == ZB_FS_OK) {
            continue;
        }
        status = 1;
        if (rc == ZB_FS_ERR_NOTFOUND) {
            console_puterrs("mv: cannot stat '");
            console_puterrs(src);
            console_puterrs("': No such file or directory\n");
        } else if (rc == ZB_FS_ERR_SAME) {
            console_puterrs("mv: '");
            console_puterrs(src);
            console_puterrs("' and '");
            console_puterrs(dst);
            console_puterrs("' are the same file\n");
        } else {
            console_puterrs("mv: cannot move '");
            console_puterrs(src);
            console_puterrs("' to '");
            console_puterrs(dst);
            console_puterrs("': ");
            console_puterrs(fs_error_text(rc));
            console_puterrc('\n');
        }
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* dispatcher                                                         */
/* ------------------------------------------------------------------ */

int zb_run_builtin(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv)
{
    if (argc <= 0) {
        return 0;
    }
    const char *cmd = argv[0];

    if (strcmp(cmd, ":") == 0 || strcmp(cmd, "true") == 0) {
        return 0;
    }
    if (strcmp(cmd, "false") == 0) {
        return 1;
    }
    if (strcmp(cmd, "echo") == 0) {
        return b_echo(argc, argv);
    }
    if (strcmp(cmd, "basename") == 0) {
        return u_basename_dirname(argc, argv, 0);
    }
    if (strcmp(cmd, "dirname") == 0) {
        return u_basename_dirname(argc, argv, 1);
    }
    if (strcmp(cmd, "seq") == 0) {
        return u_seq(argc, argv);
    }
    if (strcmp(cmd, "printf") == 0) {
        return b_printf(argc, argv);
    }
    if (strcmp(cmd, "test") == 0) {
        return b_test(sh, argc, argv, 0);
    }
    if (strcmp(cmd, "[") == 0) {
        return b_test(sh, argc, argv, 1);
    }
    if (strcmp(cmd, "set") == 0) {
        return b_set(sh, argc, argv);
    }
    if (strcmp(cmd, "unset") == 0) {
        return b_unset(sh, argc, argv);
    }
    if (strcmp(cmd, "export") == 0) {
        return b_export(sh, argc, argv);
    }
    if (strcmp(cmd, "read") == 0) {
        return b_read(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "shift") == 0) {
        return b_shift(sh, argc, argv);
    }
    if (strcmp(cmd, "exit") == 0) {
        return b_exit(sh, argc, argv);
    }
    if (strcmp(cmd, "return") == 0) {
        return b_return(sh, argc, argv);
    }
    if (strcmp(cmd, "break") == 0) {
        return b_break_continue(sh, argc, argv, ZB_FLOW_BREAK);
    }
    if (strcmp(cmd, "continue") == 0) {
        return b_break_continue(sh, argc, argv, ZB_FLOW_CONTINUE);
    }
    if (strcmp(cmd, "local") == 0) {
        return b_local(sh, argc, argv);
    }
    if (strcmp(cmd, "eval") == 0) {
        return b_eval(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "source") == 0 || strcmp(cmd, ".") == 0) {
        return b_source(sh, ctx, argc, argv);
    }
    if (strcmp(cmd, "cd") == 0) {
        return b_cd(sh, argc, argv);
    }
    if (strcmp(cmd, "pwd") == 0) {
        return b_pwd(sh, argc, argv);
    }
    if (strcmp(cmd, "mkdir") == 0) {
        return b_mkdir(sh, argc, argv);
    }
    if (strcmp(cmd, "rmdir") == 0) {
        return b_rmdir(sh, argc, argv);
    }
    if (strcmp(cmd, "rm") == 0) {
        return b_rm(sh, argc, argv);
    }
    if (strcmp(cmd, "touch") == 0) {
        return b_touch(sh, argc, argv);
    }
    if (strcmp(cmd, "cp") == 0) {
        return b_cp(sh, argc, argv);
    }
    if (strcmp(cmd, "mv") == 0) {
        return b_mv(sh, argc, argv);
    }

    int util = zb_run_util(sh, ctx, argc, argv);
    if (util != -1) {
        return util;
    }
    return -1;
}
