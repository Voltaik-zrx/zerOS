#include <zerox/zbash.h>
#include "zb_internal.h"
#include <zerox/kheap.h>
#include <zerox/string.h>
#include <zerox/console.h>
#include <zerox/kprintf.h>

/* ------------------------------------------------------------------ */
/* state lifetime                                                     */
/* ------------------------------------------------------------------ */

static void free_vars(struct zb_var *v)
{
    while (v != NULL) {
        struct zb_var *next = v->next;
        kfree(v->name);
        kfree(v->value);
        kfree(v);
        v = next;
    }
}

static void free_funcs(struct zb_func *f)
{
    while (f != NULL) {
        struct zb_func *next = f->next;
        kfree(f->name);
        kfree(f->body);
        kfree(f);
        f = next;
    }
}

static void free_files(struct zb_ramfile *f)
{
    while (f != NULL) {
        struct zb_ramfile *next = f->next;
        kfree(f->name);
        if (f->data != NULL) {
            kfree(f->data);
        }
        kfree(f);
        f = next;
    }
}

static void free_dirs(struct zb_ramdir *d)
{
    while (d != NULL) {
        struct zb_ramdir *next = d->next;
        kfree(d->name);
        kfree(d);
        d = next;
    }
}

struct zbash *zbash_create(void)
{
    struct zbash *sh = (struct zbash *)kzalloc(sizeof(*sh));
    if (sh == NULL) {
        return NULL;
    }
    sh->argv0 = "zerox";
    sh->cwd[0] = '/';
    sh->cwd[1] = '\0';
    (void)zb_var_set(sh, "PWD", "/");
    (void)zb_var_set(sh, "HOME", "/");
    (void)zb_var_set(sh, "PATH", "/bin:/usr/bin");
    (void)zb_var_set(sh, "REPLY", "");
    return sh;
}

void zbash_destroy(struct zbash *sh)
{
    if (sh == NULL) {
        return;
    }
    while (sh->frame != NULL) {
        zb_frame_pop(sh);
    }
    free_vars(sh->vars);
    free_funcs(sh->funcs);
    free_files(sh->files);
    free_dirs(sh->dirs);
    zb_pos_free(&sh->pos);
    kfree(sh);
}

int zbash_status(const struct zbash *sh)
{
    return sh != NULL ? sh->last_status : 1;
}

void zbash_set_command_cb(struct zbash *sh, zbash_command_cb cb, void *user)
{
    if (sh != NULL) {
        sh->cmd_cb = cb;
        sh->cmd_ud = user;
    }
}

void zbash_set_input_cb(struct zbash *sh, zbash_input_fn fn, void *user)
{
    if (sh != NULL) {
        sh->input_fn = fn;
        sh->input_ud = user;
    }
}

/* ------------------------------------------------------------------ */
/* cloning for command substitution subshells                         */
/* ------------------------------------------------------------------ */

static struct zb_var *clone_vars(const struct zb_var *src)
{
    struct zb_var *head = NULL;
    struct zb_var **tail = &head;
    for (const struct zb_var *v = src; v != NULL; v = v->next) {
        struct zb_var *n = (struct zb_var *)kzalloc(sizeof(*n));
        if (n == NULL) {
            free_vars(head);
            return NULL;
        }
        n->name = zb_strdup(v->name);
        n->value = zb_strdup(v->value);
        if (n->name == NULL || n->value == NULL) {
            kfree(n->name);
            kfree(n->value);
            kfree(n);
            free_vars(head);
            return NULL;
        }
        *tail = n;
        tail = &n->next;
    }
    return head;
}

static struct zb_func *clone_funcs(const struct zb_func *src)
{
    struct zb_func *head = NULL;
    struct zb_func **tail = &head;
    for (const struct zb_func *f = src; f != NULL; f = f->next) {
        struct zb_func *n = (struct zb_func *)kzalloc(sizeof(*n));
        if (n == NULL) {
            free_funcs(head);
            return NULL;
        }
        n->name = zb_strdup(f->name);
        n->body = zb_strdup(f->body);
        if (n->name == NULL || n->body == NULL) {
            kfree(n->name);
            kfree(n->body);
            kfree(n);
            free_funcs(head);
            return NULL;
        }
        *tail = n;
        tail = &n->next;
    }
    return head;
}

/* ------------------------------------------------------------------ */
/* helpers                                                            */
/* ------------------------------------------------------------------ */

static void cmd_error(const char *cmd, const char *msg)
{
    console_puterrs("zbash: ");
    if (cmd != NULL) {
        console_puterrs(cmd);
        console_puterrs(": ");
    }
    console_puterrs(msg);
    console_puterrs("\n");
}

static int node_status(struct zbash *sh, int status)
{
    sh->last_status = status & 0xff;
    return sh->last_status;
}

static void suppress_errexit(struct zbash *sh)
{
    sh->errexit_suppress++;
}

static void unsuppress_errexit(struct zbash *sh)
{
    if (sh->errexit_suppress > 0) {
        sh->errexit_suppress--;
    }
}

static void maybe_errexit(struct zbash *sh, int status)
{
    if (!sh->errexit || sh->errexit_suppress > 0 || sh->flow != ZB_FLOW_NONE) {
        return;
    }
    int st = status & 0xff;
    if (st == 0) {
        return;
    }
    sh->flow = ZB_FLOW_EXIT;
    sh->flow_level = 1;
    sh->flow_status = st;
    sh->last_status = st;
}

static int parse_assignment(const char *raw, char *name, size_t namesz,
                            const char **rhs)
{
    if (raw == NULL || !zb_is_name_start(raw[0])) {
        return 0;
    }
    size_t i = 1;
    while (zb_is_name_char(raw[i])) {
        i++;
    }
    if (raw[i] != '=') {
        return 0;
    }
    if (i + 1 > namesz) {
        return 0;
    }
    memcpy(name, raw, i);
    name[i] = '\0';
    *rhs = raw + i + 1;
    return 1;
}

static void file_sink(void *user, char c)
{
    struct zb_ramfile *f = (struct zb_ramfile *)user;
    (void)zb_file_putc(f, c);
}

static int append_fields_move(struct zb_fields *dst, struct zb_fields *src)
{
    for (int i = 0; i < src->n; i++) {
        char *s = src->v[i];
        src->v[i] = NULL;
        if (s != NULL) {
            if (zb_fields_push(dst, s) != 0) {
                return -1;
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* subshell state for pipeline stages                                 */
/* ------------------------------------------------------------------ */

struct zb_subshell {
    struct zb_var *vars;
    struct zb_func *funcs;
    struct zb_pos pos;
    char cwd[ZEROS_PATH_MAX];
    int flow;
    int flow_level;
    int flow_status;
    int last_status;
    int pipefail;
    int errexit;
    int nounset;
    int errexit_suppress;
    int last_subst_status;
};

static int subshell_begin(struct zbash *sh, struct zb_subshell *sv)
{
    struct zb_var *cv = clone_vars(sh->vars);
    if (sh->vars != NULL && cv == NULL) {
        cmd_error(NULL, "out of memory");
        return -1;
    }
    struct zb_func *cf = clone_funcs(sh->funcs);
    if (sh->funcs != NULL && cf == NULL) {
        free_vars(cv);
        cmd_error(NULL, "out of memory");
        return -1;
    }

    sv->vars = sh->vars;
    sv->funcs = sh->funcs;
    sv->pos = sh->pos;
    memcpy(sv->cwd, sh->cwd, sizeof(sv->cwd));
    sv->flow = sh->flow;
    sv->flow_level = sh->flow_level;
    sv->flow_status = sh->flow_status;
    sv->last_status = sh->last_status;
    sv->pipefail = sh->pipefail;
    sv->errexit = sh->errexit;
    sv->nounset = sh->nounset;
    sv->errexit_suppress = sh->errexit_suppress;
    sv->last_subst_status = sh->last_subst_status;

    sh->vars = cv;
    sh->funcs = cf;
    sh->pos.items = NULL;
    sh->pos.count = 0;
    if (sv->pos.count > 0 && zb_pos_set(sh, sv->pos.count, sv->pos.items) != 0) {
        zb_pos_free(&sh->pos);
        free_vars(sh->vars);
        free_funcs(sh->funcs);
        sh->vars = sv->vars;
        sh->funcs = sv->funcs;
        sh->pos = sv->pos;
        cmd_error(NULL, "out of memory");
        return -1;
    }
    sh->flow = ZB_FLOW_NONE;
    sh->flow_level = 0;
    sh->flow_status = 0;
    sh->last_subst_status = 0;
    zb_frame_push(sh);
    return 0;
}

static int subshell_end(struct zbash *sh, struct zb_subshell *sv)
{
    int st = sh->last_status;
    if (sh->flow == ZB_FLOW_EXIT || sh->flow == ZB_FLOW_RETURN) {
        st = sh->flow_status;
    }
    zb_frame_pop(sh);
    free_vars(sh->vars);
    free_funcs(sh->funcs);
    zb_pos_free(&sh->pos);
    sh->vars = sv->vars;
    sh->funcs = sv->funcs;
    sh->pos = sv->pos;
    memcpy(sh->cwd, sv->cwd, sizeof(sh->cwd));
    sh->flow = sv->flow;
    sh->flow_level = sv->flow_level;
    sh->flow_status = sv->flow_status;
    sh->last_status = sv->last_status;
    sh->last_subst_status = sv->last_subst_status;
    sh->pipefail = sv->pipefail;
    sh->errexit = sv->errexit;
    sh->nounset = sv->nounset;
    sh->errexit_suppress = sv->errexit_suppress;
    return st & 0xff;
}

/* ------------------------------------------------------------------ */
/* simple commands                                                    */
/* ------------------------------------------------------------------ */

struct saved_assign {
    char *name;
    char *new_value;
    char *old_value; /* old value when temporarily applied */
    int had_old;     /* -1 = not applied, 0 = unset before, 1 = had old */
};

static void free_temps(struct saved_assign *temps, int ntemp)
{
    if (temps == NULL) {
        return;
    }
    for (int i = 0; i < ntemp; i++) {
        kfree(temps[i].name);
        kfree(temps[i].new_value);
        kfree(temps[i].old_value);
    }
    kfree(temps);
}

static int exec_simple(struct zbash *sh, struct zb_ctx *ctx,
                       struct zb_node *n)
{
    sh->last_subst_status = 0;
    struct zb_fields args;
    zb_fields_init(&args);

    struct saved_assign *temps = NULL;
    int ntemp = 0;
    int status = 0;
    int saved_sinks = 0;
    int saved_err_sinks = 0;
    const char *saved_in = ctx->in;
    size_t saved_in_len = ctx->in_len;
    size_t saved_in_pos = ctx->in_pos;
    char *owned_in = NULL;

    if (n->nwords > 0) {
        temps = (struct saved_assign *)kzalloc((size_t)n->nwords * sizeof(*temps));
        if (temps == NULL) {
            cmd_error(NULL, "out of memory");
            sh->last_status = 1;
            return 1;
        }
    }

    int cmd_index = 0;

    /* Leading NAME=value words are variable assignments. */
    for (int i = 0; i < n->nwords; i++) {
        char name[128];
        const char *rhs = NULL;
        if (!parse_assignment(n->words[i], name, sizeof(name), &rhs)) {
            break;
        }
        struct zb_buf val;
        zb_buf_init(&val);
        if (zb_expand_plain(sh, rhs, &val) != 0) {
            zb_buf_free(&val);
            status = 1;
            goto cleanup;
        }
        temps[ntemp].name = zb_strdup(name);
        temps[ntemp].new_value = zb_strdup(zb_buf_cstr(&val));
        temps[ntemp].old_value = NULL;
        temps[ntemp].had_old = -1;
        zb_buf_free(&val);
        if (temps[ntemp].name == NULL || temps[ntemp].new_value == NULL) {
            kfree(temps[ntemp].name);
            kfree(temps[ntemp].new_value);
            temps[ntemp].name = NULL;
            temps[ntemp].new_value = NULL;
            ntemp++;
            cmd_error(NULL, "out of memory");
            status = 1;
            goto cleanup;
        }
        ntemp++;
        cmd_index = i + 1;
    }

    /* Remaining words are the command and its arguments. */
    for (int i = cmd_index; i < n->nwords; i++) {
        struct zb_fields f;
        zb_fields_init(&f);
        if (zb_expand_fields(sh, n->words[i], 1, &f) != 0) {
            zb_fields_free(&f);
            status = 1;
            goto cleanup;
        }
        if (append_fields_move(&args, &f) != 0) {
            zb_fields_free(&f);
            cmd_error(NULL, "out of memory");
            status = 1;
            goto cleanup;
        }
        zb_fields_free(&f);
    }

    /* Set up redirections before running the command. */
    for (struct zb_redir *r = n->redirs; r != NULL; r = r->next) {
        if (r->type == ZB_REDIR_ERR_TO_OUT) {
            console_dup_out_to_err();
            saved_err_sinks++;
            continue;
        }
        if (r->type == ZB_REDIR_HEREDOC) {
            char *data = NULL;
            size_t len = 0;
            if (r->quoted) {
                data = zb_strdup(r->word);
                if (data != NULL) len = strlen(data);
            } else {
                struct zb_buf expanded;
                zb_buf_init(&expanded);
                if (zb_expand_plain(sh, r->word, &expanded) == 0) {
                    data = zb_buf_take(&expanded, &len);
                } else {
                    zb_buf_free(&expanded);
                }
            }
            if (data == NULL) {
                cmd_error(NULL, "out of memory or invalid here-document expansion");
                status = 1;
                goto cleanup;
            }
            if (owned_in != NULL) kfree(owned_in);
            owned_in = data;
            ctx->in = owned_in;
            ctx->in_len = len;
            ctx->in_pos = 0;
            continue;
        }
        struct zb_buf fname;
        zb_buf_init(&fname);
        if (zb_expand_plain(sh, r->word, &fname) != 0) {
            zb_buf_free(&fname);
            status = 1;
            goto cleanup;
        }
        const char *name = zb_buf_cstr(&fname);
        if (*name == '\0') {
            cmd_error(NULL, "ambiguous redirect");
            zb_buf_free(&fname);
            status = 1;
            goto cleanup;
        }
        if (r->type == ZB_REDIR_IN || r->type == ZB_REDIR_HERESTR) {
            if (r->type == ZB_REDIR_HERESTR) {
                size_t len = strlen(name);
                char *data = (char *)kmalloc(len + 2);
                if (data == NULL) {
                    cmd_error(NULL, "out of memory");
                    zb_buf_free(&fname);
                    status = 1;
                    goto cleanup;
                }
                memcpy(data, name, len);
                data[len] = '\n';
                data[len + 1] = '\0';
                if (owned_in != NULL) kfree(owned_in);
                owned_in = data;
                ctx->in = owned_in;
                ctx->in_len = len + 1;
                ctx->in_pos = 0;
            } else {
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
                        console_puterrs(": No such file\n");
                    }
                    zb_buf_free(&fname);
                    status = 1;
                    goto cleanup;
                }
                if (owned_in != NULL) {
                    kfree(owned_in);
                }
                owned_in = data;
                ctx->in = owned_in;
                ctx->in_len = len;
                ctx->in_pos = 0;
            }
        } else {
            struct zb_ramfile *f = NULL;
            int truncate = r->type == ZB_REDIR_OUT || r->type == ZB_REDIR_ERR ||
                           r->type == ZB_REDIR_BOTH;
            int frc = zb_file_open(sh, name, truncate, &f);
            if (frc != ZB_FS_OK || f == NULL) {
                console_puterrs("zbash: ");
                console_puterrs(name);
                console_puterrs(": ");
                if (frc == ZB_FS_ERR_ISDIR) {
                    console_puterrs("Is a directory\n");
                } else if (frc == ZB_FS_ERR_NOTFOUND) {
                    console_puterrs("No such file or directory\n");
                } else if (frc == ZB_FS_ERR_NOTDIR) {
                    console_puterrs("Not a directory\n");
                } else if (frc == ZB_FS_ERR_NOMEM) {
                    console_puterrs("out of memory\n");
                } else {
                    console_puterrs("Invalid argument\n");
                }
                zb_buf_free(&fname);
                status = 1;
                goto cleanup;
            }
            if (r->type == ZB_REDIR_ERR || r->type == ZB_REDIR_ERR_APPEND) {
                console_push_err_sink(file_sink, f);
                saved_err_sinks++;
            } else if (r->type == ZB_REDIR_BOTH) {
                console_push_sink(file_sink, f);
                saved_sinks++;
                console_push_err_sink(file_sink, f);
                saved_err_sinks++;
            } else {
                console_push_sink(file_sink, f);
                saved_sinks++;
            }
        }
        zb_buf_free(&fname);
    }

    if (args.n == 0) {
        /* Assignment-only (and/or redirection-only) command. */
        for (int j = 0; j < ntemp; j++) {
            if (zb_var_set(sh, temps[j].name, temps[j].new_value) != 0) {
                cmd_error(NULL, "out of memory");
                status = 1;
                break;
            }
        }
        if (status == 0) {
            status = sh->last_subst_status & 0xff;
        }
    } else {
        /* Prefix assignments live only for this command. */
        for (int j = 0; j < ntemp; j++) {
            const char *old = zb_var_get(sh, temps[j].name);
            temps[j].had_old = (old != NULL) ? 1 : 0;
            if (old != NULL) {
                temps[j].old_value = zb_strdup(old);
                if (temps[j].old_value == NULL) {
                    cmd_error(NULL, "out of memory");
                    status = 1;
                    break;
                }
            }
            if (zb_var_set(sh, temps[j].name, temps[j].new_value) != 0) {
                cmd_error(NULL, "out of memory");
                status = 1;
                break;
            }
        }

        if (status == 0) {
            int st;
            if (zb_func_find(sh, args.v[0]) != NULL) {
                st = zb_call_function(sh, ctx, args.v[0], args.n - 1, args.v + 1);
            } else {
                st = zb_run_builtin(sh, ctx, args.n, args.v);
                if (st == -1) {
                    if (sh->cmd_cb != NULL) {
                        st = sh->cmd_cb(sh->cmd_ud, args.n, args.v);
                    } else {
                        st = ZBASH_CMD_NOT_FOUND;
                    }
                    if (st == ZBASH_CMD_NOT_FOUND) {
                        cmd_error(args.v[0], "command not found");
                        st = 127;
                    }
                }
            }
            status = st & 0xff;
        }

        for (int j = ntemp - 1; j >= 0; j--) {
            if (temps[j].had_old == 1) {
                zb_var_set(sh, temps[j].name, temps[j].old_value);
            } else if (temps[j].had_old == 0) {
                zb_var_unset(sh, temps[j].name);
            }
        }
    }

cleanup:
    while (saved_err_sinks-- > 0) {
        console_pop_err_sink();
    }
    while (saved_sinks-- > 0) {
        console_pop_sink();
    }
    if (owned_in != NULL) {
        kfree(owned_in);
    }
    ctx->in = saved_in;
    ctx->in_len = saved_in_len;
    ctx->in_pos = saved_in_pos;
    free_temps(temps, ntemp);
    zb_fields_free(&args);
    sh->last_status = status & 0xff;
    maybe_errexit(sh, status);
    return sh->last_status;
}

/* ------------------------------------------------------------------ */
/* nodes                                                              */
/* ------------------------------------------------------------------ */

static int exec_node(struct zbash *sh, struct zb_ctx *ctx, struct zb_node *n);

static int exec_pipeline(struct zbash *sh, struct zb_ctx *ctx,
                         struct zb_node *n)
{
    struct zb_node *cmds[32];
    int ncmds = 0;
    int negate = n->flag;

    struct zb_node *stack[32];
    int sp = 0;
    struct zb_node *cur = n;
    /* Collect operands of the binary pipeline tree left-to-right. */
    if (cur->type != ZB_N_PIPE) {
        cmds[ncmds++] = cur;
    } else {
        stack[sp++] = cur;
        while (sp > 0) {
            struct zb_node *x = stack[--sp];
            if (x->type == ZB_N_PIPE) {
                if (x->b != NULL) {
                    if (sp >= 32) return node_status(sh, 1);
                    stack[sp++] = x->b;
                }
                if (x->a != NULL) {
                    if (sp >= 32) return node_status(sh, 1);
                    stack[sp++] = x->a;
                }
            } else {
                if (ncmds >= 32) {
                    cmd_error(NULL, "pipeline too long");
                    return node_status(sh, 1);
                }
                cmds[ncmds++] = x;
            }
        }
    }

    if (ncmds == 1) {
        int st;
        if (negate) {
            suppress_errexit(sh);
            st = exec_node(sh, ctx, cmds[0]);
            unsuppress_errexit(sh);
            st = (st == 0) ? 1 : 0;
        } else {
            st = exec_node(sh, ctx, cmds[0]);
            maybe_errexit(sh, st);
        }
        return node_status(sh, st);
    }

    char *prev = NULL;
    size_t prev_len = 0;
    int last_status = 0;
    int pipe_status = 0;
    if (negate) {
        suppress_errexit(sh);
    }

    for (int i = 0; i < ncmds; i++) {
        struct zb_ctx stage = *ctx;
        if (i > 0) {
            stage.in = prev != NULL ? prev : "";
            stage.in_len = prev_len;
            stage.in_pos = 0;
        }

        struct zb_subshell sv;
        if (subshell_begin(sh, &sv) != 0) {
            if (negate) {
                unsuppress_errexit(sh);
            }
            if (prev != NULL) {
                kfree(prev);
            }
            return node_status(sh, 1);
        }

        if (i < ncmds - 1) {
            struct zb_capture cap;
            zb_capture_begin(&cap);
            (void)exec_node(sh, &stage, cmds[i]);
            int command_status = sh->last_status;
            size_t out_len = 0;
            int oom = 0;
            char *out = zb_capture_end(&cap, &out_len, &oom);
            last_status = subshell_end(sh, &sv);
            if (command_status != 0) pipe_status = command_status;
            if (oom || out == NULL) {
                if (negate) {
                    unsuppress_errexit(sh);
                }
                cmd_error(NULL, "out of memory");
                if (out != NULL) {
                    kfree(out);
                }
                if (prev != NULL) {
                    kfree(prev);
                }
                return node_status(sh, 1);
            }
            if (prev != NULL) {
                kfree(prev);
            }
            prev = out;
            prev_len = out_len;
        } else {
            (void)exec_node(sh, &stage, cmds[i]);
            int command_status = sh->last_status;
            last_status = subshell_end(sh, &sv);
            if (command_status != 0) pipe_status = command_status;
            if (prev != NULL) {
                kfree(prev);
                prev = NULL;
            }
        }
    }
    if (prev != NULL) {
        kfree(prev);
    }
    if (negate) {
        unsuppress_errexit(sh);
    }
    if (sh->pipefail && pipe_status != 0) last_status = pipe_status;
    if (negate) {
        last_status = (last_status == 0) ? 1 : 0;
    } else {
        maybe_errexit(sh, last_status);
    }
    return node_status(sh, last_status);
}

static int exec_while(struct zbash *sh, struct zb_ctx *ctx, struct zb_node *n)
{
    int status = 0;
    for (;;) {
        suppress_errexit(sh);
        int cs = exec_node(sh, ctx, n->a);
        unsuppress_errexit(sh);
        if (sh->flow != ZB_FLOW_NONE) {
            return node_status(sh, sh->last_status);
        }
        int go = n->flag ? (cs != 0) : (cs == 0);
        if (!go) {
            break;
        }
        status = exec_node(sh, ctx, n->b);
        if (sh->flow == ZB_FLOW_BREAK) {
            if (sh->flow_level <= 1) {
                zb_clear_flow(sh);
                status = 0;
                break;
            }
            sh->flow_level--;
            return node_status(sh, status);
        }
        if (sh->flow == ZB_FLOW_CONTINUE) {
            if (sh->flow_level <= 1) {
                zb_clear_flow(sh);
                continue;
            }
            sh->flow_level--;
            return node_status(sh, status);
        }
        if (sh->flow != ZB_FLOW_NONE) {
            return node_status(sh, status);
        }
    }
    return node_status(sh, status);
}

static int exec_for(struct zbash *sh, struct zb_ctx *ctx, struct zb_node *n)
{
    struct zb_fields items;
    zb_fields_init(&items);

    if (n->nwords == 0) {
        for (int i = 0; i < sh->pos.count; i++) {
            char *copy = zb_strdup(sh->pos.items[i]);
            if (copy == NULL || zb_fields_push(&items, copy) != 0) {
                zb_fields_free(&items);
                cmd_error(NULL, "out of memory");
                return node_status(sh, 1);
            }
        }
    } else {
        for (int i = 0; i < n->nwords; i++) {
            struct zb_fields f;
            zb_fields_init(&f);
            if (zb_expand_fields(sh, n->words[i], 1, &f) != 0) {
                zb_fields_free(&f);
                zb_fields_free(&items);
                return node_status(sh, 1);
            }
            if (append_fields_move(&items, &f) != 0) {
                zb_fields_free(&f);
                zb_fields_free(&items);
                cmd_error(NULL, "out of memory");
                return node_status(sh, 1);
            }
            zb_fields_free(&f);
        }
    }

    int status = 0;
    for (int i = 0; i < items.n; i++) {
        if (zb_var_set(sh, n->name, items.v[i]) != 0) {
            cmd_error(NULL, "out of memory");
            status = 1;
            break;
        }
        status = exec_node(sh, ctx, n->a);
        if (sh->flow == ZB_FLOW_BREAK) {
            if (sh->flow_level <= 1) {
                zb_clear_flow(sh);
                status = 0;
                break;
            }
            sh->flow_level--;
            break;
        }
        if (sh->flow == ZB_FLOW_CONTINUE) {
            if (sh->flow_level <= 1) {
                zb_clear_flow(sh);
                continue;
            }
            sh->flow_level--;
            break;
        }
        if (sh->flow != ZB_FLOW_NONE) {
            break;
        }
    }
    zb_fields_free(&items);
    return node_status(sh, status);
}

static int arith_eval_raw(struct zbash *sh, const char *expr, int64_t *out)
{
    return zb_eval_arith(sh, expr, strlen(expr), out);
}

static int exec_arith(struct zbash *sh, struct zb_ctx *ctx, struct zb_node *n)
{
    (void)ctx;
    int64_t v = 0;
    if (arith_eval_raw(sh, n->word, &v) != 0) {
        node_status(sh, 1);
        maybe_errexit(sh, 1);
        return sh->last_status;
    }
    int st = (v == 0) ? 1 : 0;
    node_status(sh, st);
    maybe_errexit(sh, st);
    return sh->last_status;
}

static int exec_for_arith(struct zbash *sh, struct zb_ctx *ctx,
                          struct zb_node *n)
{
    int64_t v = 0;
    if (n->arith_a != NULL && n->arith_a[0] != '\0' &&
        arith_eval_raw(sh, n->arith_a, &v) != 0) {
        return node_status(sh, 1);
    }
    int status = 0;
    for (;;) {
        if (n->arith_b != NULL && n->arith_b[0] != '\0') {
            v = 0;
            if (arith_eval_raw(sh, n->arith_b, &v) != 0) {
                status = 1;
                break;
            }
            if (v == 0) {
                break;
            }
        }
        status = exec_node(sh, ctx, n->a);
        if (sh->flow == ZB_FLOW_BREAK) {
            if (sh->flow_level <= 1) {
                zb_clear_flow(sh);
                status = 0;
                break;
            }
            sh->flow_level--;
            break;
        }
        if (sh->flow == ZB_FLOW_CONTINUE) {
            if (sh->flow_level <= 1) {
                zb_clear_flow(sh);
            } else {
                sh->flow_level--;
                break;
            }
        } else if (sh->flow != ZB_FLOW_NONE) {
            break;
        }
        if (n->arith_c != NULL && n->arith_c[0] != '\0' &&
            arith_eval_raw(sh, n->arith_c, &v) != 0) {
            status = 1;
            break;
        }
    }
    return node_status(sh, status);
}

static int exec_case(struct zbash *sh, struct zb_ctx *ctx, struct zb_node *n)
{
    struct zb_buf wb;
    zb_buf_init(&wb);
    if (zb_expand_plain(sh, n->word, &wb) != 0) {
        zb_buf_free(&wb);
        return node_status(sh, 1);
    }
    const char *word = zb_buf_cstr(&wb);
    int status = 0;

    for (struct zb_case_item *it = n->cases; it != NULL; it = it->next) {
        int matched = 0;
        for (int i = 0; i < it->npats && !matched; i++) {
            struct zb_buf pb;
            zb_buf_init(&pb);
            if (zb_expand_pattern(sh, it->pats[i], &pb) != 0) {
                zb_buf_free(&pb);
                zb_buf_free(&wb);
                return node_status(sh, 1);
            }
            if (zb_pat_match(zb_buf_cstr(&pb), word, 0)) {
                matched = 1;
            }
            zb_buf_free(&pb);
        }
        if (matched) {
            status = it->body != NULL ? exec_node(sh, ctx, it->body) : 0;
            break;
        }
    }
    zb_buf_free(&wb);
    return node_status(sh, status);
}

static int exec_node(struct zbash *sh, struct zb_ctx *ctx, struct zb_node *n)
{
    if (n == NULL) {
        return node_status(sh, 0);
    }
    switch (n->type) {
    case ZB_N_SIMPLE:
        return exec_simple(sh, ctx, n);
    case ZB_N_SEQ: {
        int st = exec_node(sh, ctx, n->a);
        if (sh->flow != ZB_FLOW_NONE) {
            return node_status(sh, st);
        }
        st = exec_node(sh, ctx, n->b);
        return node_status(sh, st);
    }
    case ZB_N_AND: {
        suppress_errexit(sh);
        int st = exec_node(sh, ctx, n->a);
        unsuppress_errexit(sh);
        if (sh->flow != ZB_FLOW_NONE) {
            return node_status(sh, st);
        }
        if (st == 0) {
            st = exec_node(sh, ctx, n->b);
        }
        return node_status(sh, st);
    }
    case ZB_N_OR: {
        suppress_errexit(sh);
        int st = exec_node(sh, ctx, n->a);
        unsuppress_errexit(sh);
        if (sh->flow != ZB_FLOW_NONE) {
            return node_status(sh, st);
        }
        if (st != 0) {
            st = exec_node(sh, ctx, n->b);
        }
        return node_status(sh, st);
    }
    case ZB_N_PIPE:
        return exec_pipeline(sh, ctx, n);
    case ZB_N_IF: {
        suppress_errexit(sh);
        int cs = exec_node(sh, ctx, n->a);
        unsuppress_errexit(sh);
        if (sh->flow != ZB_FLOW_NONE) {
            return node_status(sh, cs);
        }
        int st = 0;
        if (cs == 0) {
            st = exec_node(sh, ctx, n->b);
        } else if (n->c != NULL) {
            st = exec_node(sh, ctx, n->c);
        }
        return node_status(sh, st);
    }
    case ZB_N_WHILE:
        return exec_while(sh, ctx, n);
    case ZB_N_FOR:
        return exec_for(sh, ctx, n);
    case ZB_N_CASE:
        return exec_case(sh, ctx, n);
    case ZB_N_ARITH:
        return exec_arith(sh, ctx, n);
    case ZB_N_FOR_ARITH:
        return exec_for_arith(sh, ctx, n);
    case ZB_N_FUNC:
        if (zb_func_set(sh, n->name, n->body_text) != 0) {
            cmd_error(NULL, "out of memory");
            return node_status(sh, 1);
        }
        return node_status(sh, 0);
    case ZB_N_GROUP: {
        int st = exec_node(sh, ctx, n->a);
        return node_status(sh, st);
    }
    case ZB_N_SUBSHELL: {
        struct zb_subshell sv;
        if (subshell_begin(sh, &sv) != 0) {
            return node_status(sh, 1);
        }
        (void)exec_node(sh, ctx, n->a);
        int st = subshell_end(sh, &sv);
        maybe_errexit(sh, st);
        return node_status(sh, st);
    }
    default:
        cmd_error(NULL, "internal: bad AST node");
        return node_status(sh, 1);
    }
}

/* ------------------------------------------------------------------ */
/* function calls                                                     */
/* ------------------------------------------------------------------ */

int zb_call_function(struct zbash *sh, struct zb_ctx *ctx, const char *name,
                     int argc, char **argv)
{
    struct zb_func *f = zb_func_find(sh, name);
    if (f == NULL) {
        return ZBASH_CMD_NOT_FOUND;
    }
    char *body = zb_strdup(f->body);
    if (body == NULL) {
        cmd_error(NULL, "out of memory");
        return 1;
    }

    struct zb_pos saved_pos = sh->pos;
    sh->pos.items = NULL;
    sh->pos.count = 0;
    if (zb_pos_set(sh, argc, argv) != 0) {
        kfree(body);
        sh->pos = saved_pos;
        cmd_error(NULL, "out of memory");
        return 1;
    }

    if (sh->function_depth >= 64) {
        kfree(body);
        sh->pos = saved_pos;
        cmd_error(name, "maximum function recursion depth exceeded");
        sh->last_status = 1;
        return 1;
    }

    zb_frame_push(sh);
    sh->function_depth++;

    int rc = zb_eval_ctx(sh, body, ctx, NULL);
    int st = sh->last_status;
    if (rc != ZBASH_OK) {
        st = 2;
    }
    if (sh->flow == ZB_FLOW_RETURN) {
        st = sh->flow_status;
        zb_clear_flow(sh);
    } else if (sh->flow == ZB_FLOW_EXIT) {
        st = sh->flow_status;
    }

    sh->function_depth--;
    zb_frame_pop(sh);
    zb_pos_free(&sh->pos);
    sh->pos = saved_pos;
    kfree(body);
    sh->last_status = st & 0xff;
    return st & 0xff;
}

/* ------------------------------------------------------------------ */
/* evaluation entry points                                            */
/* ------------------------------------------------------------------ */

int zb_eval_ctx(struct zbash *sh, const char *src, struct zb_ctx *ctx,
                int *incomplete)
{
    if (incomplete != NULL) {
        *incomplete = 0;
    }

    struct zb_arena arena;
    zb_arena_init(&arena);
    struct zb_node *root = NULL;
    char err[160];
    err[0] = '\0';

    int rc = zb_parse(src, &arena, &root, err, sizeof(err));
    if (rc == ZBASH_INCOMPLETE) {
        if (incomplete != NULL) {
            *incomplete = 1;
        }
        zb_arena_free(&arena);
        return ZBASH_INCOMPLETE;
    }
    if (rc != ZBASH_OK) {
        if (err[0] != '\0') {
            console_puterrs("zbash: ");
            console_puterrs(err);
            console_puterrs("\n");
        }
        zb_arena_free(&arena);
        sh->last_status = 2;
        return ZBASH_ERROR;
    }

    if (root != NULL) {
        exec_node(sh, ctx, root);
    }
    zb_arena_free(&arena);
    return ZBASH_OK;
}

char *zb_capture_source(struct zbash *sh, const char *src, size_t *len,
                        int *status)
{
    struct zb_subshell sv;
    if (subshell_begin(sh, &sv) != 0) {
        if (len != NULL) {
            *len = 0;
        }
        if (status != NULL) {
            *status = 1;
        }
        return zb_strndup("", 0);
    }

    /* Command substitution runs with errexit disabled, like a fresh
     * shell; the caller still sees the substitution status through
     * last_subst_status. */
    sh->errexit = 0;
    struct zb_capture cap;
    zb_capture_begin(&cap);
    struct zb_ctx inner_ctx;
    inner_ctx.in = NULL;
    inner_ctx.in_len = 0;
    inner_ctx.in_pos = 0;
    int rc = zb_eval_ctx(sh, src, &inner_ctx, NULL);
    int st = sh->last_status;
    if (sh->flow == ZB_FLOW_EXIT || sh->flow == ZB_FLOW_RETURN) {
        st = sh->flow_status;
    } else if (rc != ZBASH_OK) {
        st = 2;
    }
    size_t out_len = 0;
    int oom = 0;
    char *out = zb_capture_end(&cap, &out_len, &oom);

    (void)subshell_end(sh, &sv);
    /* The caller sees stdout status unchanged; command-substitution status is
     * kept separately so assignment-only commands can expose it. */
    sh->last_subst_status = st & 0xff;

    if (rc != ZBASH_OK) {
        /* A syntax error is an error message, not command output. */
        if (rc == ZBASH_ERROR && out != NULL) {
            console_puts(out);
        } else if (rc == ZBASH_INCOMPLETE) {
            console_puterrs("zbash: unexpected end of input\n");
        }
        if (out != NULL) {
            kfree(out);
        }
        out = NULL;
        out_len = 0;
    }
    if (oom) {
        if (out != NULL) {
            kfree(out);
        }
        out = NULL;
        out_len = 0;
        cmd_error(NULL, "out of memory");
    }
    if (len != NULL) {
        *len = out_len;
    }
    if (status != NULL) {
        *status = st & 0xff;
    }
    if (out == NULL) {
        out = zb_strndup("", 0);
        if (out == NULL && len != NULL) {
            *len = 0;
        }
    }
    return out;
}

int zbash_eval(struct zbash *sh, const char *source, int *incomplete)
{
    if (sh == NULL) {
        return ZBASH_ERROR;
    }
    if (incomplete != NULL) {
        *incomplete = 0;
    }
    zb_clear_flow(sh);
    struct zb_ctx ctx;
    ctx.in = NULL;
    ctx.in_len = 0;
    ctx.in_pos = 0;

    int rc = zb_eval_ctx(sh, source, &ctx, incomplete);
    if (rc != ZBASH_OK) {
        return rc;
    }

    if (sh->flow == ZB_FLOW_EXIT || sh->flow == ZB_FLOW_RETURN) {
        int st = sh->flow_status;
        zb_clear_flow(sh);
        sh->last_status = st & 0xff;
    } else if (sh->flow == ZB_FLOW_BREAK || sh->flow == ZB_FLOW_CONTINUE) {
        zb_clear_flow(sh);
    }
    return ZBASH_OK;
}
