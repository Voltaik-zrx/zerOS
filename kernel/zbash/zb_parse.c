#include <zerox/zbash.h>
#include "zb_internal.h"
#include <zerox/kheap.h>
#include <zerox/string.h>

/* ------------------------------------------------------------------ */
/* tokens                                                             */
/* ------------------------------------------------------------------ */

enum {
    T_EOF = 0,
    T_WORD,
    T_SEP,          /* ; or newline */
    T_PIPE,         /* | */
    T_AND,          /* && */
    T_OR,           /* || */
    T_LPAREN,       /* ( */
    T_RPAREN,       /* ) */
    T_REDIR_OUT,    /* > */
    T_REDIR_APPEND, /* >> */
    T_REDIR_IN,     /* < */
    T_DSEMI,        /* ;; */
    T_AMP,          /* single & (unsupported outside arithmetic) */
    T_DLESS,        /* << */
    T_HERESTRING,   /* <<< */
    T_HEREDOC,      /* resolved body */
    T_REDIR_ERR,
    T_REDIR_ERR_APPEND,
    T_REDIR_ERR_TO_OUT,
    T_REDIR_BOTH
};

struct token {
    int type;
    char *text;
    int quoted;
    size_t pos;
    size_t end;
};

struct lexer {
    const char *src;
    size_t len;
    size_t i;
    struct zb_arena *arena;
    struct token *toks;
    int ntoks;
    int cap;
    int failed;
    int incomplete;
    char *err;
    size_t errlen;
};

static void lex_error(struct lexer *lx, int incomplete, const char *msg)
{
    if (lx->failed) {
        return;
    }
    lx->failed = 1;
    lx->incomplete = incomplete;
    if (lx->err != NULL && lx->errlen > 0) {
        size_t i = 0;
        for (; msg[i] != '\0' && i + 1 < lx->errlen; i++) {
            lx->err[i] = msg[i];
        }
        lx->err[i] = '\0';
    }
}

static int lex_push(struct lexer *lx, int type, const char *text,
                    int quoted, size_t pos, size_t end)
{
    if (lx->ntoks == lx->cap) {
        int ncap = lx->cap > 0 ? lx->cap * 2 : 64;
        struct token *nt = (struct token *)kmalloc((size_t)ncap * sizeof(*nt));
        if (nt == NULL) {
            lex_error(lx, 0, "out of memory");
            return -1;
        }
        if (lx->toks != NULL) {
            if (lx->ntoks > 0) {
                memcpy(nt, lx->toks, (size_t)lx->ntoks * sizeof(*nt));
            }
            kfree(lx->toks);
        }
        lx->toks = nt;
        lx->cap = ncap;
    }
    struct token *t = &lx->toks[lx->ntoks++];
    t->type = type;
    t->text = NULL;
    if (text != NULL) {
        t->text = zb_arena_strdup(lx->arena, text);
        if (t->text == NULL) {
            lex_error(lx, 0, "out of memory");
            return -1;
        }
    }
    t->quoted = quoted;
    t->pos = pos;
    t->end = end;
    return 0;
}

/* Raw-copy helpers.  They append the exact source spelling to buf so the
 * expansion stage can later perform quote removal and expansion. */

static int copy_squote(struct lexer *lx, struct zb_buf *buf)
{
    size_t i = lx->i; /* at opening ' */
    zb_buf_putc(buf, lx->src[i++]);
    while (i < lx->len) {
        char c = lx->src[i++];
        zb_buf_putc(buf, c);
        if (c == '\'') {
            lx->i = i;
            return 0;
        }
    }
    lex_error(lx, 1, "unterminated single quote");
    return -1;
}

static int copy_dquote(struct lexer *lx, struct zb_buf *buf);
static int copy_dollar_paren(struct lexer *lx, struct zb_buf *buf);
static int copy_dollar_brace(struct lexer *lx, struct zb_buf *buf);

static int copy_dquote(struct lexer *lx, struct zb_buf *buf)
{
    size_t i = lx->i; /* at opening " */
    zb_buf_putc(buf, lx->src[i++]);
    while (i < lx->len) {
        char c = lx->src[i];
        if (c == '"') {
            zb_buf_putc(buf, c);
            lx->i = i + 1;
            return 0;
        }
        if (c == '\\') {
            if (i + 1 >= lx->len) {
                lex_error(lx, 1, "unterminated double quote");
                return -1;
            }
            if (lx->src[i + 1] == '\n') {
                i += 2; /* line continuation inside quotes */
                continue;
            }
            zb_buf_putc(buf, lx->src[i]);
            zb_buf_putc(buf, lx->src[i + 1]);
            i += 2;
            continue;
        }
        if (c == '$' && i + 1 < lx->len && lx->src[i + 1] == '(') {
            lx->i = i;
            if (copy_dollar_paren(lx, buf) != 0) {
                return -1;
            }
            i = lx->i;
            continue;
        }
        if (c == '$' && i + 1 < lx->len && lx->src[i + 1] == '{') {
            lx->i = i;
            if (copy_dollar_brace(lx, buf) != 0) {
                return -1;
            }
            i = lx->i;
            continue;
        }
        zb_buf_putc(buf, c);
        i++;
    }
    lex_error(lx, 1, "unterminated double quote");
    return -1;
}

static int copy_dollar_brace(struct lexer *lx, struct zb_buf *buf)
{
    size_t i = lx->i; /* at $ */
    zb_buf_putc(buf, lx->src[i++]);
    zb_buf_putc(buf, lx->src[i++]); /* { */
    int depth = 1;
    while (i < lx->len) {
        char c = lx->src[i];
        if (c == '\\' && i + 1 < lx->len) {
            zb_buf_putc(buf, lx->src[i]);
            zb_buf_putc(buf, lx->src[i + 1]);
            i += 2;
            continue;
        }
        if (c == '\'') {
            lx->i = i;
            if (copy_squote(lx, buf) != 0) {
                return -1;
            }
            i = lx->i;
            continue;
        }
        if (c == '"') {
            lx->i = i;
            if (copy_dquote(lx, buf) != 0) {
                return -1;
            }
            i = lx->i;
            continue;
        }
        if (c == '$' && i + 1 < lx->len && lx->src[i + 1] == '(') {
            lx->i = i;
            if (copy_dollar_paren(lx, buf) != 0) {
                return -1;
            }
            i = lx->i;
            continue;
        }
        zb_buf_putc(buf, c);
        i++;
        if (c == '{') {
            depth++;
        } else if (c == '}') {
            depth--;
            if (depth == 0) {
                lx->i = i;
                return 0;
            }
        }
    }
    lex_error(lx, 1, "unterminated parameter expansion");
    return -1;
}

static int copy_dollar_paren(struct lexer *lx, struct zb_buf *buf)
{
    size_t i = lx->i; /* at $ */
    zb_buf_putc(buf, lx->src[i++]); /* $ */
    zb_buf_putc(buf, lx->src[i++]); /* ( */

    if (i < lx->len && lx->src[i] == '(') {
        /* arithmetic expansion $(( ... )) */
        zb_buf_putc(buf, lx->src[i++]);
        int depth = 1;
        while (i < lx->len) {
            char c = lx->src[i];
            if (c == '\\' && i + 1 < lx->len) {
                zb_buf_putc(buf, lx->src[i]);
                zb_buf_putc(buf, lx->src[i + 1]);
                i += 2;
                continue;
            }
            if (c == '\'') {
                lx->i = i;
                if (copy_squote(lx, buf) != 0) {
                    return -1;
                }
                i = lx->i;
                continue;
            }
            if (c == '"') {
                lx->i = i;
                if (copy_dquote(lx, buf) != 0) {
                    return -1;
                }
                i = lx->i;
                continue;
            }
            if (c == '$' && i + 1 < lx->len && lx->src[i + 1] == '{') {
                lx->i = i;
                if (copy_dollar_brace(lx, buf) != 0) {
                    return -1;
                }
                i = lx->i;
                continue;
            }
            if (c == '(') {
                depth++;
                zb_buf_putc(buf, c);
                i++;
                continue;
            }
            if (c == ')') {
                if (depth > 1) {
                    depth--;
                    zb_buf_putc(buf, c);
                    i++;
                    continue;
                }
                if (i + 1 < lx->len && lx->src[i + 1] == ')') {
                    zb_buf_putc(buf, ')');
                    zb_buf_putc(buf, ')');
                    lx->i = i + 2;
                    return 0;
                }
                lex_error(lx, 0, "arithmetic expansion requires '))'");
                return -1;
            }
            zb_buf_putc(buf, c);
            i++;
        }
        lex_error(lx, 1, "unterminated arithmetic expansion");
        return -1;
    }

    /* command substitution $( ... ) */
    int depth = 1;
    while (i < lx->len) {
        char c = lx->src[i];
        if (c == '\\' && i + 1 < lx->len) {
            zb_buf_putc(buf, lx->src[i]);
            zb_buf_putc(buf, lx->src[i + 1]);
            i += 2;
            continue;
        }
        if (c == '\'') {
            lx->i = i;
            if (copy_squote(lx, buf) != 0) {
                return -1;
            }
            i = lx->i;
            continue;
        }
        if (c == '"') {
            lx->i = i;
            if (copy_dquote(lx, buf) != 0) {
                return -1;
            }
            i = lx->i;
            continue;
        }
        if (c == '$' && i + 1 < lx->len && lx->src[i + 1] == '(') {
            lx->i = i;
            if (copy_dollar_paren(lx, buf) != 0) {
                return -1;
            }
            i = lx->i;
            continue;
        }
        if (c == '$' && i + 1 < lx->len && lx->src[i + 1] == '{') {
            lx->i = i;
            if (copy_dollar_brace(lx, buf) != 0) {
                return -1;
            }
            i = lx->i;
            continue;
        }
        if (c == '(') {
            depth++;
            zb_buf_putc(buf, c);
            i++;
            continue;
        }
        if (c == ')') {
            depth--;
            zb_buf_putc(buf, c);
            i++;
            if (depth == 0) {
                lx->i = i;
                return 0;
            }
            continue;
        }
        zb_buf_putc(buf, c);
        i++;
    }
    lex_error(lx, 1, "unterminated command substitution");
    return -1;
}

static int scan_word(struct lexer *lx, struct zb_buf *buf, int *quoted)
{
    *quoted = 0;
    while (lx->i < lx->len) {
        char c = lx->src[lx->i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
            c == ';' || c == '|' || c == '&' || c == '<' || c == '>' ||
            c == '(' || c == ')') {
            break;
        }
        if (c == '\\') {
            if (lx->i + 1 >= lx->len) {
                lex_error(lx, 1, "backslash at end of input");
                return -1;
            }
            if (lx->src[lx->i + 1] == '\n') {
                lx->i += 2;
                continue;
            }
            zb_buf_putc(buf, '\\');
            zb_buf_putc(buf, lx->src[lx->i + 1]);
            lx->i += 2;
            *quoted = 1;
            continue;
        }
        if (c == '\'') {
            *quoted = 1;
            if (copy_squote(lx, buf) != 0) {
                return -1;
            }
            continue;
        }
        if (c == '"') {
            *quoted = 1;
            if (copy_dquote(lx, buf) != 0) {
                return -1;
            }
            continue;
        }
        if (c == '$' && lx->i + 1 < lx->len && lx->src[lx->i + 1] == '(') {
            if (copy_dollar_paren(lx, buf) != 0) {
                return -1;
            }
            continue;
        }
        if (c == '$' && lx->i + 1 < lx->len && lx->src[lx->i + 1] == '{') {
            if (copy_dollar_brace(lx, buf) != 0) {
                return -1;
            }
            continue;
        }
        zb_buf_putc(buf, c);
        lx->i++;
    }
    return 0;
}

static int lex_all(struct lexer *lx)
{
    const char *src = lx->src;
    size_t len = lx->len;

    while (lx->i < len) {
        char c = src[lx->i];
        if (c == ' ' || c == '\t' || c == '\r') {
            lx->i++;
            continue;
        }
        if (c == '\\' && lx->i + 1 < len && src[lx->i + 1] == '\n') {
            lx->i += 2;
            continue;
        }
        if (c == '\\' && lx->i + 1 >= len) {
            lex_error(lx, 1, "backslash at end of input");
            return -1;
        }
        if (c == '#') {
            while (lx->i < len && src[lx->i] != '\n') {
                lx->i++;
            }
            continue;
        }
        if (c == '\n' || c == ';') {
            size_t pos = lx->i;
            if (c == ';' && lx->i + 1 < len && src[lx->i + 1] == ';') {
                lx->i += 2;
                if (lex_push(lx, T_DSEMI, NULL, 0, pos, lx->i) != 0) {
                    return -1;
                }
                continue;
            }
            lx->i++;
            if (lex_push(lx, T_SEP, NULL, 0, pos, lx->i) != 0) {
                return -1;
            }
            continue;
        }
        if (c == '|') {
            size_t pos = lx->i;
            if (lx->i + 1 < len && src[lx->i + 1] == '|') {
                lx->i += 2;
                if (lex_push(lx, T_OR, NULL, 0, pos, lx->i) != 0) {
                    return -1;
                }
            } else {
                lx->i++;
                if (lex_push(lx, T_PIPE, NULL, 0, pos, lx->i) != 0) {
                    return -1;
                }
            }
            continue;
        }
        if (c == '&') {
            size_t pos = lx->i;
            if (lx->i + 1 < len && src[lx->i + 1] == '>') {
                lx->i += 2;
                if (lex_push(lx, T_REDIR_BOTH, NULL, 0, pos, lx->i) != 0) {
                    return -1;
                }
                continue;
            }
            if (lx->i + 1 < len && src[lx->i + 1] == '&') {
                lx->i += 2;
                if (lex_push(lx, T_AND, NULL, 0, pos, lx->i) != 0) {
                    return -1;
                }
                continue;
            }
            lx->i++;
            if (lex_push(lx, T_AMP, NULL, 0, pos, lx->i) != 0) {
                return -1;
            }
            continue;
        }
        if (c == '2' && lx->i + 1 < len && src[lx->i + 1] == '>') {
            size_t pos = lx->i;
            if (lx->i + 3 < len && src[lx->i + 2] == '&' &&
                src[lx->i + 3] == '1') {
                lx->i += 4;
                if (lex_push(lx, T_REDIR_ERR_TO_OUT, NULL, 0, pos, lx->i) != 0) return -1;
            } else if (lx->i + 2 < len && src[lx->i + 2] == '>') {
                lx->i += 3;
                if (lex_push(lx, T_REDIR_ERR_APPEND, NULL, 0, pos, lx->i) != 0) return -1;
            } else {
                lx->i += 2;
                if (lex_push(lx, T_REDIR_ERR, NULL, 0, pos, lx->i) != 0) return -1;
            }
            continue;
        }
        if (c == '>') {
            size_t pos = lx->i;
            if (lx->i + 1 < len && src[lx->i + 1] == '>') {
                lx->i += 2;
                if (lex_push(lx, T_REDIR_APPEND, NULL, 0, pos, lx->i) != 0) {
                    return -1;
                }
            } else {
                lx->i++;
                if (lex_push(lx, T_REDIR_OUT, NULL, 0, pos, lx->i) != 0) {
                    return -1;
                }
            }
            continue;
        }
        if (c == '<') {
            size_t pos = lx->i;
            if (lx->i + 2 < len && src[lx->i + 1] == '<' &&
                src[lx->i + 2] == '<') {
                lx->i += 3;
                if (lex_push(lx, T_HERESTRING, NULL, 0, pos, lx->i) != 0) {
                    return -1;
                }
                continue;
            }
            if (lx->i + 1 < len && src[lx->i + 1] == '<') {
                /* Kept as a token so arithmetic commands can contain <<;
                 * the parser still rejects here-documents outside them. */
                lx->i += 2;
                if (lex_push(lx, T_DLESS, NULL, 0, pos, lx->i) != 0) {
                    return -1;
                }
                continue;
            }
            lx->i++;
            if (lex_push(lx, T_REDIR_IN, NULL, 0, pos, lx->i) != 0) {
                return -1;
            }
            continue;
        }
        if (c == '(') {
            size_t pos = lx->i++;
            if (lex_push(lx, T_LPAREN, NULL, 0, pos, lx->i) != 0) {
                return -1;
            }
            continue;
        }
        if (c == ')') {
            size_t pos = lx->i++;
            if (lex_push(lx, T_RPAREN, NULL, 0, pos, lx->i) != 0) {
                return -1;
            }
            continue;
        }

        size_t pos = lx->i;
        struct zb_buf wb;
        zb_buf_init(&wb);
        int quoted = 0;
        if (scan_word(lx, &wb, &quoted) != 0) {
            zb_buf_free(&wb);
            return -1;
        }
        if (wb.len == 0) {
            zb_buf_free(&wb);
            lex_error(lx, 0, "unexpected character");
            return -1;
        }
        char *text = zb_arena_strndup(lx->arena, wb.data, wb.len);
        zb_buf_free(&wb);
        if (text == NULL) {
            lex_error(lx, 0, "out of memory");
            return -1;
        }
        if (lex_push(lx, T_WORD, text, quoted, pos, lx->i) != 0) {
            return -1;
        }
    }

    if (lex_push(lx, T_EOF, NULL, 0, len, len) != 0) {
        return -1;
    }
    return 0;
}

/* Resolve here-document bodies after lexing. Body text is opaque to the
 * lexer, so tokens produced from it are removed before parsing the AST. */
static int lex_consume_heredocs(struct lexer *lx)
{
    size_t active_newline = (size_t)-1;
    size_t body_cursor = 0;
    for (int i = 0; i + 1 < lx->ntoks; i++) {
        struct token *op = &lx->toks[i];
        if (op->type != T_DLESS) continue;
        /* The same token represents << inside (( arithmetic )). Preserve
         * that operator when its nearest raw opener has no closing pair yet. */
        size_t last_open = (size_t)-1, last_close = (size_t)-1;
        for (size_t p = 0; p + 1 < op->pos; p++) {
            if (lx->src[p] == '(' && lx->src[p + 1] == '(') last_open = p;
            if (lx->src[p] == ')' && lx->src[p + 1] == ')') last_close = p;
        }
        if (last_open != (size_t)-1 &&
            (last_close == (size_t)-1 || last_open > last_close)) continue;
        struct token *delimiter = &lx->toks[i + 1];
        if (delimiter->type != T_WORD) {
            lex_error(lx, 0, "expected here-document delimiter");
            return -1;
        }
        const char *nl = NULL;
        for (size_t p = op->end; p < lx->len; p++) {
            if (lx->src[p] == '\n') { nl = lx->src + p; break; }
        }
        if (nl == NULL) {
            lex_error(lx, 1, "here-document needs a body line");
            return -1;
        }
        size_t nlpos = (size_t)(nl - lx->src);
        if (nlpos != active_newline) {
            active_newline = nlpos;
            body_cursor = nlpos + 1;
        }
        /* Delimiter tokens keep their raw source quoting; the closing line
         * and body boundary use the quote-removed word (e.g. "EOF" -> EOF). */
        char delim_buf[ZEROS_NAME_MAX * 4];
        size_t delim_len = 0;
        for (const char *q = delimiter->text; *q != '\0'; q++) {
            char c = *q;
            if (c == '\'' || c == '"') {
                continue;
            }
            if (c == '\\' && q[1] != '\0') {
                q++;
                c = *q;
            }
            if (delim_len + 1 >= sizeof(delim_buf)) {
                break;
            }
            delim_buf[delim_len++] = c;
        }
        delim_buf[delim_len] = '\0';
        size_t body_start = body_cursor;
        size_t line = body_cursor;
        size_t body_end = (size_t)-1;
        size_t after_delim = 0;
        while (line <= lx->len) {
            size_t end = line;
            while (end < lx->len && lx->src[end] != '\n') end++;
            size_t cmp_end = end;
            if (cmp_end > line && lx->src[cmp_end - 1] == '\r') cmp_end--;
            if (cmp_end - line == delim_len &&
                memcmp(lx->src + line, delim_buf, delim_len) == 0) {
                body_end = line;
                after_delim = end < lx->len ? end + 1 : end;
                break;
            }
            if (end == lx->len) break;
            line = end + 1;
        }
        if (body_end == (size_t)-1) {
            lex_error(lx, 1, "unterminated here-document");
            return -1;
        }
        char *body = zb_arena_strndup(lx->arena, lx->src + body_start,
                                      body_end - body_start);
        if (body == NULL) {
            lex_error(lx, 0, "out of memory");
            return -1;
        }
        delimiter->text = body;
        op->type = T_HEREDOC;
        for (int j = i + 2; j < lx->ntoks; j++) {
            if (lx->toks[j].pos >= body_start &&
                lx->toks[j].pos < after_delim) {
                lx->toks[j].type = -1;
            }
        }
        body_cursor = after_delim;
    }
    for (int i = 0; i < lx->ntoks; i++) {
        if (lx->toks[i].type != T_DLESS) continue;
        lex_error(lx, 1, "here-document needs a body line");
        return -1;
    }
    int out = 0;
    for (int i = 0; i < lx->ntoks; i++) {
        if (lx->toks[i].type != -1) lx->toks[out++] = lx->toks[i];
    }
    lx->ntoks = out;
    return 0;
}

/* ------------------------------------------------------------------ */
/* parser                                                             */
/* ------------------------------------------------------------------ */

struct parser {
    const char *src;
    size_t len;
    struct token *toks;
    int ntoks;
    int cur;
    struct zb_arena *arena;
    char *err;
    size_t errlen;
    int failed;
    int incomplete;
    size_t last_end;
};

static void p_error(struct parser *p, int incomplete, const char *msg)
{
    if (p->failed) {
        return;
    }
    p->failed = 1;
    p->incomplete = incomplete;
    if (p->err != NULL && p->errlen > 0) {
        size_t i = 0;
        for (; msg[i] != '\0' && i + 1 < p->errlen; i++) {
            p->err[i] = msg[i];
        }
        p->err[i] = '\0';
    }
}

static struct token *peek(struct parser *p)
{
    return &p->toks[p->cur];
}

static struct token *peek_n(struct parser *p, int n)
{
    int idx = p->cur + n;
    if (idx >= p->ntoks) {
        idx = p->ntoks - 1;
    }
    return &p->toks[idx];
}

static struct token *advance(struct parser *p)
{
    struct token *t = &p->toks[p->cur];
    if (t->type != T_EOF) {
        p->last_end = t->end;
        p->cur++;
    }
    return t;
}

static int tok_word_is(struct token *t, const char *w)
{
    return t->type == T_WORD && !t->quoted && strcmp(t->text, w) == 0;
}

static void skip_seps(struct parser *p)
{
    while (peek(p)->type == T_SEP) {
        advance(p);
    }
}

static int is_reserved(const char *w)
{
    return strcmp(w, "then") == 0 || strcmp(w, "elif") == 0 ||
           strcmp(w, "else") == 0 || strcmp(w, "fi") == 0 ||
           strcmp(w, "do") == 0 || strcmp(w, "done") == 0 ||
           strcmp(w, "esac") == 0;
}

static int at_stop(struct parser *p, const char *s1, const char *s2,
                   const char *s3, int allow_rparen)
{
    struct token *t = peek(p);
    if (t->type == T_EOF) {
        return 1;
    }
    if (t->type == T_DSEMI) {
        return 1;
    }
    if (allow_rparen && t->type == T_RPAREN) {
        return 1;
    }
    if (t->type == T_WORD && !t->quoted) {
        if (s1 != NULL && strcmp(t->text, s1) == 0) return 1;
        if (s2 != NULL && strcmp(t->text, s2) == 0) return 1;
        if (s3 != NULL && strcmp(t->text, s3) == 0) return 1;
    }
    return 0;
}

static int expect_word(struct parser *p, const char *w)
{
    if (tok_word_is(peek(p), w)) {
        advance(p);
        return 0;
    }
    if (peek(p)->type == T_EOF) {
        p_error(p, 1, "unexpected end of input");
    } else {
        p_error(p, 0, "syntax error: missing keyword");
    }
    return -1;
}

static struct zb_node *new_node(struct parser *p, int type)
{
    struct zb_node *n = (struct zb_node *)zb_arena_alloc(p->arena, sizeof(*n));
    if (n == NULL) {
        p_error(p, 0, "out of memory");
        return NULL;
    }
    memset(n, 0, sizeof(*n));
    n->type = type;
    return n;
}

struct wvec {
    char **v;
    int n;
    int cap;
};

static void wvec_init(struct wvec *w)
{
    w->v = NULL;
    w->n = 0;
    w->cap = 0;
}

static void wvec_free(struct wvec *w)
{
    if (w->v != NULL) {
        kfree(w->v);
    }
    w->v = NULL;
    w->n = 0;
    w->cap = 0;
}

static int wvec_push(struct parser *p, struct wvec *w, char *s)
{
    if (w->n == w->cap) {
        int ncap = w->cap > 0 ? w->cap * 2 : 8;
        char **nv = (char **)kmalloc((size_t)ncap * sizeof(char *));
        if (nv == NULL) {
            p_error(p, 0, "out of memory");
            return -1;
        }
        if (w->v != NULL) {
            if (w->n > 0) {
                memcpy(nv, w->v, (size_t)w->n * sizeof(char *));
            }
            kfree(w->v);
        }
        w->v = nv;
        w->cap = ncap;
    }
    w->v[w->n++] = s;
    return 0;
}

static char **wvec_commit(struct parser *p, struct wvec *w, int *out_n)
{
    *out_n = w->n;
    if (w->n == 0) {
        wvec_free(w);
        return NULL;
    }
    char **arr = (char **)zb_arena_alloc(p->arena, (size_t)w->n * sizeof(char *));
    if (arr == NULL) {
        wvec_free(w);
        p_error(p, 0, "out of memory");
        return NULL;
    }
    memcpy(arr, w->v, (size_t)w->n * sizeof(char *));
    wvec_free(w);
    return arr;
}

static struct zb_node *parse_list(struct parser *p, const char *s1,
                                  const char *s2, const char *s3,
                                  int allow_rparen, int allow_empty);

static struct zb_node *make_seq(struct parser *p, struct zb_node *a,
                                struct zb_node *b)
{
    if (a == NULL) {
        return b;
    }
    if (b == NULL) {
        return a;
    }
    struct zb_node *s = new_node(p, ZB_N_SEQ);
    if (s == NULL) {
        return NULL;
    }
    s->a = a;
    s->b = b;
    return s;
}

static struct zb_node *parse_simple(struct parser *p)
{
    struct wvec wv;
    wvec_init(&wv);
    struct zb_redir *redirs = NULL;
    struct zb_redir **rtail = &redirs;
    int nredirs = 0;

    for (;;) {
        struct token *t = peek(p);
        if (t->type == T_EOF || t->type == T_SEP || t->type == T_PIPE ||
            t->type == T_AND || t->type == T_OR || t->type == T_RPAREN ||
            t->type == T_DSEMI) {
            break;
        }
        if (t->type == T_REDIR_OUT || t->type == T_REDIR_APPEND ||
            t->type == T_REDIR_IN || t->type == T_HERESTRING ||
            t->type == T_HEREDOC || t->type == T_REDIR_ERR ||
            t->type == T_REDIR_ERR_APPEND || t->type == T_REDIR_ERR_TO_OUT ||
            t->type == T_REDIR_BOTH) {
            int rtype = ZB_REDIR_OUT;
            if (t->type == T_REDIR_APPEND) rtype = ZB_REDIR_APPEND;
            if (t->type == T_REDIR_IN) rtype = ZB_REDIR_IN;
            if (t->type == T_HERESTRING) rtype = ZB_REDIR_HERESTR;
            if (t->type == T_HEREDOC) rtype = ZB_REDIR_HEREDOC;
            if (t->type == T_REDIR_ERR) rtype = ZB_REDIR_ERR;
            if (t->type == T_REDIR_ERR_APPEND) rtype = ZB_REDIR_ERR_APPEND;
            if (t->type == T_REDIR_ERR_TO_OUT) rtype = ZB_REDIR_ERR_TO_OUT;
            if (t->type == T_REDIR_BOTH) rtype = ZB_REDIR_BOTH;
            advance(p);
            if (rtype != ZB_REDIR_ERR_TO_OUT && peek(p)->type != T_WORD) {
                if (peek(p)->type == T_EOF) {
                    p_error(p, 1, "missing redirection target");
                } else {
                    p_error(p, 0, "missing redirection target");
                }
                wvec_free(&wv);
                return NULL;
            }
            struct token *wt = rtype == ZB_REDIR_ERR_TO_OUT ? NULL : advance(p);
            struct zb_redir *r =
                (struct zb_redir *)zb_arena_alloc(p->arena, sizeof(*r));
            if (r == NULL) {
                p_error(p, 0, "out of memory");
                wvec_free(&wv);
                return NULL;
            }
            memset(r, 0, sizeof(*r));
            r->type = rtype;
            r->word = wt != NULL ? wt->text : NULL;
            r->quoted = wt != NULL ? wt->quoted : 0;
            *rtail = r;
            rtail = &r->next;
            nredirs++;
            continue;
        }
        if (t->type == T_AMP) {
            wvec_free(&wv);
            p_error(p, 0, "background jobs (&) are not supported");
            return NULL;
        }
        if (t->type == T_DLESS) {
            wvec_free(&wv);
            p_error(p, 0, "here-documents are not supported yet");
            return NULL;
        }
        if (t->type == T_WORD) {
            advance(p);
            if (wvec_push(p, &wv, t->text) != 0) {
                wvec_free(&wv);
                return NULL;
            }
            continue;
        }
        p_error(p, 0, "syntax error near unexpected token");
        wvec_free(&wv);
        return NULL;
    }

    if (wv.n == 0 && nredirs == 0) {
        wvec_free(&wv);
        p_error(p, 0, "expected command");
        return NULL;
    }

    struct zb_node *n = new_node(p, ZB_N_SIMPLE);
    if (n == NULL) {
        wvec_free(&wv);
        return NULL;
    }
    n->words = wvec_commit(p, &wv, &n->nwords);
    if (p->failed) {
        wvec_free(&wv);
        return NULL;
    }
    n->redirs = redirs;
    return n;
}

static struct zb_node *parse_command(struct parser *p);

static int is_compound_node(struct zb_node *n)
{
    if (n == NULL) {
        return 0;
    }
    return n->type == ZB_N_GROUP || n->type == ZB_N_SUBSHELL ||
           n->type == ZB_N_IF || n->type == ZB_N_WHILE ||
           n->type == ZB_N_FOR || n->type == ZB_N_FOR_ARITH ||
           n->type == ZB_N_CASE || n->type == ZB_N_ARITH;
}

static struct zb_node *parse_function_def(struct parser *p, char *name)
{
    /* current token is '('; consume () */
    advance(p); /* ( */
    if (peek(p)->type != T_RPAREN) {
        if (peek(p)->type == T_EOF) {
            p_error(p, 1, "unexpected end of input in function definition");
        } else {
            p_error(p, 0, "expected ')' in function definition");
        }
        return NULL;
    }
    advance(p); /* ) */

    if (peek(p)->type == T_EOF) {
        p_error(p, 1, "missing function body");
        return NULL;
    }
    if (peek(p)->type == T_SEP) {
        p_error(p, 0, "function body must be a compound command");
        return NULL;
    }

    size_t body_start = peek(p)->pos;
    struct zb_node *body = parse_command(p);
    if (p->failed) {
        return NULL;
    }
    if (!is_compound_node(body)) {
        p_error(p, 0, "function body must be a compound command");
        return NULL;
    }
    size_t body_end = p->last_end;
    char *body_text = zb_arena_strndup(p->arena, p->src + body_start,
                                       body_end - body_start);
    if (body_text == NULL) {
        p_error(p, 0, "out of memory");
        return NULL;
    }

    struct zb_node *fn = new_node(p, ZB_N_FUNC);
    if (fn == NULL) {
        return NULL;
    }
    fn->name = name;
    fn->body_text = body_text;
    return fn;
}

static struct zb_node *parse_group(struct parser *p)
{
    advance(p); /* { */
    struct zb_node *body = parse_list(p, "}", NULL, NULL, 0, 0);
    if (p->failed) {
        return NULL;
    }
    if (expect_word(p, "}") != 0) {
        return NULL;
    }
    struct zb_node *n = new_node(p, ZB_N_GROUP);
    if (n == NULL) {
        return NULL;
    }
    n->a = body;
    return n;
}

static struct zb_node *parse_subshell(struct parser *p)
{
    advance(p); /* ( */
    struct zb_node *body = parse_list(p, NULL, NULL, NULL, 1, 0);
    if (p->failed) {
        return NULL;
    }
    if (peek(p)->type != T_RPAREN) {
        if (peek(p)->type == T_EOF) {
            p_error(p, 1, "unexpected end of input in subshell");
        } else {
            p_error(p, 0, "expected ')'");
        }
        return NULL;
    }
    advance(p);
    struct zb_node *n = new_node(p, ZB_N_SUBSHELL);
    if (n == NULL) {
        return NULL;
    }
    n->a = body;
    return n;
}

static struct zb_node *parse_if_tail(struct parser *p)
{
    /* The leading 'if' or 'elif' keyword has already been consumed. */
    struct zb_node *cond = parse_list(p, "then", NULL, NULL, 0, 0);
    if (p->failed) {
        return NULL;
    }
    if (expect_word(p, "then") != 0) {
        return NULL;
    }
    struct zb_node *then_body = parse_list(p, "elif", "else", "fi", 0, 0);
    if (p->failed) {
        return NULL;
    }

    struct zb_node *else_body = NULL;
    if (tok_word_is(peek(p), "elif")) {
        advance(p);
        else_body = parse_if_tail(p);
        if (p->failed) {
            return NULL;
        }
    } else if (tok_word_is(peek(p), "else")) {
        advance(p);
        else_body = parse_list(p, "fi", NULL, NULL, 0, 0);
        if (p->failed) {
            return NULL;
        }
    }
    if (else_body == NULL && !(tok_word_is(peek(p), "fi"))) {
        if (peek(p)->type == T_EOF) {
            p_error(p, 1, "unexpected end of input in 'if'");
        } else {
            p_error(p, 0, "expected 'fi'");
        }
        return NULL;
    }
    if (expect_word(p, "fi") != 0) {
        return NULL;
    }
    struct zb_node *n = new_node(p, ZB_N_IF);
    if (n == NULL) {
        return NULL;
    }
    n->a = cond;
    n->b = then_body;
    n->c = else_body;
    return n;
}

static struct zb_node *parse_if(struct parser *p)
{
    advance(p); /* if */
    return parse_if_tail(p);
}

static struct zb_node *parse_case(struct parser *p)
{
    advance(p); /* case */

    if (peek(p)->type != T_WORD) {
        if (peek(p)->type == T_EOF) {
            p_error(p, 1, "unexpected end of input after 'case'");
        } else {
            p_error(p, 0, "expected word after 'case'");
        }
        return NULL;
    }
    char *word = advance(p)->text;

    skip_seps(p);
    if (peek(p)->type == T_EOF) {
        p_error(p, 1, "unexpected end of input in 'case'");
        return NULL;
    }
    if (!tok_word_is(peek(p), "in")) {
        p_error(p, 0, "expected 'in' after 'case'");
        return NULL;
    }
    advance(p);

    struct zb_case_item *items = NULL;
    struct zb_case_item **tail = &items;

    for (;;) {
        skip_seps(p);
        if (peek(p)->type == T_EOF) {
            p_error(p, 1, "unexpected end of input in 'case'");
            return NULL;
        }
        if (tok_word_is(peek(p), "esac")) {
            advance(p);
            break;
        }
        if (peek(p)->type == T_LPAREN) {
            advance(p);
        }

        struct wvec wv;
        wvec_init(&wv);
        for (;;) {
            if (peek(p)->type == T_EOF) {
                wvec_free(&wv);
                p_error(p, 1, "unexpected end of input in 'case' pattern");
                return NULL;
            }
            if (peek(p)->type != T_WORD) {
                wvec_free(&wv);
                p_error(p, 0, "expected pattern in 'case'");
                return NULL;
            }
            struct token *pt = advance(p);
            if (wvec_push(p, &wv, pt->text) != 0) {
                wvec_free(&wv);
                return NULL;
            }
            if (peek(p)->type == T_PIPE) {
                advance(p);
                continue;
            }
            break;
        }
        if (peek(p)->type != T_RPAREN) {
            wvec_free(&wv);
            if (peek(p)->type == T_EOF) {
                p_error(p, 1, "unexpected end of input in 'case' pattern");
            } else {
                p_error(p, 0, "expected ')' after 'case' pattern");
            }
            return NULL;
        }
        advance(p);

        struct zb_case_item *it =
            (struct zb_case_item *)zb_arena_alloc(p->arena, sizeof(*it));
        if (it == NULL) {
            wvec_free(&wv);
            p_error(p, 0, "out of memory");
            return NULL;
        }
        memset(it, 0, sizeof(*it));
        it->pats = wvec_commit(p, &wv, &it->npats);
        if (p->failed) {
            wvec_free(&wv);
            return NULL;
        }

        it->body = parse_list(p, "esac", NULL, NULL, 0, 1);
        if (p->failed) {
            return NULL;
        }

        *tail = it;
        tail = &it->next;

        if (peek(p)->type == T_DSEMI) {
            advance(p);
            continue;
        }
        if (tok_word_is(peek(p), "esac")) {
            advance(p);
            break;
        }
        if (peek(p)->type == T_EOF) {
            p_error(p, 1, "unexpected end of input in 'case'");
        } else {
            p_error(p, 0, "expected ';;' or 'esac'");
        }
        return NULL;
    }

    struct zb_node *n = new_node(p, ZB_N_CASE);
    if (n == NULL) {
        return NULL;
    }
    n->word = word;
    n->cases = items;
    return n;
}

static int is_double_lparen(struct parser *p)
{
    struct token *a = peek(p);
    struct token *b = peek_n(p, 1);
    return a->type == T_LPAREN && b->type == T_LPAREN && a->end == b->pos;
}

/* Consume (( ... )) and return the raw arithmetic expression text. */
static char *parse_double_paren_expr(struct parser *p)
{
    advance(p); /* first ( */
    struct token *open2 = advance(p); /* second ( */
    size_t start = open2->end;
    int depth = 0;
    int found = 0;
    size_t end_pos = 0;

    while (peek(p)->type != T_EOF) {
        struct token *t = peek(p);
        if (t->type == T_LPAREN) {
            depth++;
            advance(p);
        } else if (t->type == T_RPAREN) {
            if (depth == 0) {
                if (peek_n(p, 1)->type == T_RPAREN) {
                    end_pos = t->pos;
                    advance(p);
                    advance(p);
                    found = 1;
                    break;
                }
                p_error(p, 0, "expected '))' to close arithmetic expression");
                return NULL;
            }
            depth--;
            advance(p);
        } else {
            advance(p);
        }
    }
    if (!found) {
        p_error(p, 1, "unexpected end of input in arithmetic expression");
        return NULL;
    }
    char *expr = zb_arena_strndup(p->arena, p->src + start, end_pos - start);
    if (expr == NULL) {
        p_error(p, 0, "out of memory");
    }
    return expr;
}

static struct zb_node *parse_arith_command(struct parser *p)
{
    char *expr = parse_double_paren_expr(p);
    if (expr == NULL) {
        return NULL;
    }
    struct zb_node *n = new_node(p, ZB_N_ARITH);
    if (n == NULL) {
        return NULL;
    }
    n->word = expr;
    return n;
}

static struct zb_node *parse_for_arith(struct parser *p)
{
    char *expr = parse_double_paren_expr(p);
    if (expr == NULL) {
        return NULL;
    }

    int semis[2];
    int nsemi = 0;
    int depth = 0;
    for (size_t i = 0; expr[i] != '\0'; i++) {
        char c = expr[i];
        if (c == '(') {
            depth++;
        } else if (c == ')' && depth > 0) {
            depth--;
        } else if (c == ';' && depth == 0) {
            if (nsemi >= 2) {
                p_error(p, 0, "too many ';' in arithmetic 'for'");
                return NULL;
            }
            semis[nsemi++] = (int)i;
        }
    }
    if (nsemi != 2) {
        p_error(p, 0, "arithmetic 'for' needs two ';' separators");
        return NULL;
    }
    char *init = zb_arena_strndup(p->arena, expr, (size_t)semis[0]);
    char *cond = zb_arena_strndup(p->arena, expr + semis[0] + 1,
                                  (size_t)(semis[1] - semis[0] - 1));
    char *step = zb_arena_strdup(p->arena, expr + semis[1] + 1);
    if (init == NULL || cond == NULL || step == NULL) {
        p_error(p, 0, "out of memory");
        return NULL;
    }

    skip_seps(p);
    if (peek(p)->type == T_EOF) {
        p_error(p, 1, "unexpected end of input in arithmetic 'for'");
        return NULL;
    }
    if (expect_word(p, "do") != 0) {
        return NULL;
    }
    struct zb_node *body = parse_list(p, "done", NULL, NULL, 0, 0);
    if (p->failed) {
        return NULL;
    }
    if (expect_word(p, "done") != 0) {
        return NULL;
    }

    struct zb_node *n = new_node(p, ZB_N_FOR_ARITH);
    if (n == NULL) {
        return NULL;
    }
    n->arith_a = init;
    n->arith_b = cond;
    n->arith_c = step;
    n->a = body;
    return n;
}

static struct zb_node *parse_for(struct parser *p)
{
    advance(p); /* for */
    if (is_double_lparen(p)) {
        return parse_for_arith(p);
    }
    if (peek(p)->type != T_WORD || !zb_is_name_start(peek(p)->text[0])) {
        if (peek(p)->type == T_EOF) {
            p_error(p, 1, "unexpected end of input after 'for'");
        } else {
            p_error(p, 0, "expected variable name after 'for'");
        }
        return NULL;
    }
    char *name = peek(p)->text;
    for (const char *q = name + 1; *q != '\0'; q++) {
        if (!zb_is_name_char(*q)) {
            p_error(p, 0, "invalid variable name in 'for'");
            return NULL;
        }
    }
    advance(p);

    struct wvec wv;
    wvec_init(&wv);

    if (tok_word_is(peek(p), "in")) {
        advance(p);
        while (peek(p)->type == T_WORD) {
            struct token *t = advance(p);
            if (wvec_push(p, &wv, t->text) != 0) {
                wvec_free(&wv);
                return NULL;
            }
        }
        if (peek(p)->type == T_EOF) {
            wvec_free(&wv);
            p_error(p, 1, "unexpected end of input in 'for'");
            return NULL;
        }
        if (peek(p)->type != T_SEP) {
            wvec_free(&wv);
            p_error(p, 0, "expected separator before 'do'");
            return NULL;
        }
    }

    skip_seps(p);
    if (expect_word(p, "do") != 0) {
        wvec_free(&wv);
        return NULL;
    }
    struct zb_node *body = parse_list(p, "done", NULL, NULL, 0, 0);
    if (p->failed) {
        wvec_free(&wv);
        return NULL;
    }
    if (expect_word(p, "done") != 0) {
        wvec_free(&wv);
        return NULL;
    }

    struct zb_node *n = new_node(p, ZB_N_FOR);
    if (n == NULL) {
        wvec_free(&wv);
        return NULL;
    }
    n->name = name;
    n->words = wvec_commit(p, &wv, &n->nwords);
    if (p->failed) {
        wvec_free(&wv);
        return NULL;
    }
    n->a = body;
    return n;
}

static struct zb_node *parse_while(struct parser *p, int until)
{
    advance(p); /* while / until */
    struct zb_node *cond = parse_list(p, "do", NULL, NULL, 0, 0);
    if (p->failed) {
        return NULL;
    }
    if (expect_word(p, "do") != 0) {
        return NULL;
    }
    struct zb_node *body = parse_list(p, "done", NULL, NULL, 0, 0);
    if (p->failed) {
        return NULL;
    }
    if (expect_word(p, "done") != 0) {
        return NULL;
    }
    struct zb_node *n = new_node(p, ZB_N_WHILE);
    if (n == NULL) {
        return NULL;
    }
    n->a = cond;
    n->b = body;
    n->flag = until;
    return n;
}

static struct zb_node *parse_function_keyword(struct parser *p)
{
    advance(p); /* function */
    if (peek(p)->type != T_WORD || !zb_is_name_start(peek(p)->text[0])) {
        if (peek(p)->type == T_EOF) {
            p_error(p, 1, "unexpected end of input after 'function'");
        } else {
            p_error(p, 0, "expected function name");
        }
        return NULL;
    }
    char *name = peek(p)->text;
    advance(p);
    if (peek(p)->type == T_LPAREN) {
        advance(p);
        if (peek(p)->type != T_RPAREN) {
            p_error(p, peek(p)->type == T_EOF, "expected ')'");
            return NULL;
        }
        advance(p);
    }
    if (peek(p)->type == T_EOF) {
        p_error(p, 1, "missing function body");
        return NULL;
    }
    if (peek(p)->type == T_SEP || peek(p)->type == T_RPAREN) {
        p_error(p, 0, "function body must be a compound command");
        return NULL;
    }
    size_t body_start = peek(p)->pos;
    struct zb_node *body = parse_command(p);
    if (p->failed) {
        return NULL;
    }
    if (!is_compound_node(body)) {
        p_error(p, 0, "function body must be a compound command");
        return NULL;
    }
    size_t body_end = p->last_end;
    char *body_text = zb_arena_strndup(p->arena, p->src + body_start,
                                       body_end - body_start);
    if (body_text == NULL) {
        p_error(p, 0, "out of memory");
        return NULL;
    }
    struct zb_node *fn = new_node(p, ZB_N_FUNC);
    if (fn == NULL) {
        return NULL;
    }
    fn->name = name;
    fn->body_text = body_text;
    return fn;
}

static struct zb_node *parse_command(struct parser *p)
{
    struct token *t = peek(p);
    if (t->type == T_EOF) {
        p_error(p, 1, "unexpected end of input");
        return NULL;
    }
    if (t->type == T_LPAREN) {
        if (is_double_lparen(p)) {
            return parse_arith_command(p);
        }
        return parse_subshell(p);
    }
    if (t->type == T_RPAREN) {
        p_error(p, 0, "unexpected ')'");
        return NULL;
    }
    if (t->type == T_WORD && !t->quoted) {
        if (strcmp(t->text, "if") == 0) {
            return parse_if(p);
        }
        if (strcmp(t->text, "for") == 0) {
            return parse_for(p);
        }
        if (strcmp(t->text, "case") == 0) {
            return parse_case(p);
        }
        if (strcmp(t->text, "while") == 0) {
            return parse_while(p, 0);
        }
        if (strcmp(t->text, "until") == 0) {
            return parse_while(p, 1);
        }
        if (strcmp(t->text, "{") == 0) {
            return parse_group(p);
        }
        if (strcmp(t->text, "function") == 0) {
            return parse_function_keyword(p);
        }
        if (is_reserved(t->text) || strcmp(t->text, "}") == 0) {
            p_error(p, 0, "unexpected reserved word");
            return NULL;
        }
        if (zb_is_name_start(t->text[0]) &&
            peek_n(p, 1)->type == T_LPAREN &&
            peek_n(p, 2)->type == T_RPAREN) {
            char *name = t->text;
            if (p->cur + 1 < p->ntoks) {
                /* validate name is a plain identifier */
                int ok = 1;
                for (const char *q = name + 1; *q != '\0'; q++) {
                    if (!zb_is_name_char(*q)) {
                        ok = 0;
                        break;
                    }
                }
                if (ok) {
                    advance(p); /* name, current now '(' */
                    return parse_function_def(p, name);
                }
            }
        }
    }
    return parse_simple(p);
}

static struct zb_node *parse_pipeline(struct parser *p)
{
    int negate = 0;
    while (tok_word_is(peek(p), "!")) {
        advance(p);
        negate = !negate;
    }

    struct zb_node *left = parse_command(p);
    if (p->failed) {
        return NULL;
    }

    int had_pipe = 0;
    while (peek(p)->type == T_PIPE) {
        advance(p);
        had_pipe = 1;
        skip_seps(p);
        struct zb_node *right = parse_command(p);
        if (p->failed) {
            return NULL;
        }
        struct zb_node *pn = new_node(p, ZB_N_PIPE);
        if (pn == NULL) {
            return NULL;
        }
        pn->a = left;
        pn->b = right;
        left = pn;
    }

    if (negate || had_pipe) {
        if (left->type == ZB_N_PIPE && had_pipe) {
            left->flag = negate;
            return left;
        }
        struct zb_node *pn = new_node(p, ZB_N_PIPE);
        if (pn == NULL) {
            return NULL;
        }
        pn->a = left;
        pn->b = NULL;
        pn->flag = negate;
        return pn;
    }
    return left;
}

static struct zb_node *parse_and_or(struct parser *p)
{
    struct zb_node *left = parse_pipeline(p);
    if (p->failed) {
        return NULL;
    }
    for (;;) {
        int type;
        if (peek(p)->type == T_AND) {
            type = ZB_N_AND;
        } else if (peek(p)->type == T_OR) {
            type = ZB_N_OR;
        } else {
            break;
        }
        advance(p);
        skip_seps(p);
        struct zb_node *right = parse_pipeline(p);
        if (p->failed) {
            return NULL;
        }
        struct zb_node *n = new_node(p, type);
        if (n == NULL) {
            return NULL;
        }
        n->a = left;
        n->b = right;
        left = n;
    }
    return left;
}

static struct zb_node *parse_list(struct parser *p, const char *s1,
                                  const char *s2, const char *s3,
                                  int allow_rparen, int allow_empty)
{
    skip_seps(p);
    struct zb_node *list = NULL;

    for (;;) {
        if (p->failed) {
            return NULL;
        }
        if (at_stop(p, s1, s2, s3, allow_rparen)) {
            break;
        }
        struct zb_node *ao = parse_and_or(p);
        if (p->failed) {
            return NULL;
        }
        list = make_seq(p, list, ao);
        if (p->failed) {
            return NULL;
        }
        if (peek(p)->type == T_SEP) {
            skip_seps(p);
            continue;
        }
        if (at_stop(p, s1, s2, s3, allow_rparen)) {
            break;
        }
        if (peek(p)->type == T_WORD && !peek(p)->quoted &&
            (is_reserved(peek(p)->text) || strcmp(peek(p)->text, "}") == 0)) {
            /* A closing keyword can follow a compound command without a
             * separator only in malformed input; let the caller handle
             * expected keywords via expect_word. */
            break;
        }
        p_error(p, 0, "syntax error: unexpected token");
        return NULL;
    }

    if (list == NULL && !allow_empty) {
        if (peek(p)->type == T_EOF) {
            p_error(p, 1, "unexpected end of input");
        } else {
            p_error(p, 0, "expected command");
        }
        return NULL;
    }
    return list;
}

int zb_parse(const char *src, struct zb_arena *arena, struct zb_node **out,
             char *err, size_t errlen)
{
    struct lexer lx;
    memset(&lx, 0, sizeof(lx));
    lx.src = src;
    lx.len = strlen(src);
    lx.arena = arena;
    lx.err = err;
    lx.errlen = errlen;
    if (err != NULL && errlen > 0) {
        err[0] = '\0';
    }

    *out = NULL;

    /* A line ending in an unescaped backslash-newline is a continuation:
     * nothing should run until the next physical line arrives. */
    if (lx.len > 0 && src[lx.len - 1] == '\n') {
        size_t j = lx.len - 1;
        size_t bs = 0;
        while (j > 0 && src[j - 1] == '\\') {
            bs++;
            j--;
        }
        if ((bs & 1u) != 0) {
            return ZBASH_INCOMPLETE;
        }
    }

    if (lex_all(&lx) != 0 || lex_consume_heredocs(&lx) != 0) {
        int rc = lx.incomplete ? ZBASH_INCOMPLETE : ZBASH_ERROR;
        if (lx.toks != NULL) {
            kfree(lx.toks);
        }
        return rc;
    }

    struct parser p;
    memset(&p, 0, sizeof(p));
    p.src = src;
    p.len = lx.len;
    p.toks = lx.toks;
    p.ntoks = lx.ntoks;
    p.arena = arena;
    p.err = err;
    p.errlen = errlen;

    struct zb_node *root = parse_list(&p, NULL, NULL, NULL, 0, 1);
    if (!p.failed) {
        skip_seps(&p);
        if (peek(&p)->type != T_EOF) {
            p_error(&p, 0, "syntax error: trailing tokens");
        }
    }

    if (lx.toks != NULL) {
        kfree(lx.toks);
    }

    if (p.failed) {
        return p.incomplete ? ZBASH_INCOMPLETE : ZBASH_ERROR;
    }
    *out = root;
    return ZBASH_OK;
}
