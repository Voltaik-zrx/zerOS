#ifndef ZEROX_ZB_INTERNAL_H
#define ZEROX_ZB_INTERNAL_H

#include <zerox/types.h>
#include <zerox/zbash.h>
#include <zeros/syscall.h>

#define ZB_DEVICE_READ_MAX (64u * 1024u)
#define ZB_CAPTURE_MAX (64u * 1024u)

/* ------------------------------------------------------------------ */
/* arena: parse-time memory, released in one go                       */
/* ------------------------------------------------------------------ */

struct zb_arena_chunk {
    struct zb_arena_chunk *next;
    size_t size;
    size_t used;
};

struct zb_arena {
    struct zb_arena_chunk *head;
};

void zb_arena_init(struct zb_arena *a);
void *zb_arena_alloc(struct zb_arena *a, size_t size);
char *zb_arena_strndup(struct zb_arena *a, const char *s, size_t n);
char *zb_arena_strdup(struct zb_arena *a, const char *s);
void zb_arena_free(struct zb_arena *a);

/* ------------------------------------------------------------------ */
/* growable byte buffer                                               */
/* ------------------------------------------------------------------ */

struct zb_buf {
    char *data;
    size_t len;
    size_t cap;
    int oom;
};

void zb_buf_init(struct zb_buf *b);
void zb_buf_free(struct zb_buf *b);
int zb_buf_reserve(struct zb_buf *b, size_t extra);
void zb_buf_putc(struct zb_buf *b, char c);
void zb_buf_putn(struct zb_buf *b, const char *s, size_t n);
void zb_buf_puts(struct zb_buf *b, const char *s);
void zb_buf_put_i64(struct zb_buf *b, int64_t v);
void zb_buf_put_u64(struct zb_buf *b, uint64_t v, unsigned base, int upper);
const char *zb_buf_cstr(struct zb_buf *b);
/* Transfers ownership of a NUL-terminated buffer to the caller. */
char *zb_buf_take(struct zb_buf *b, size_t *len);
void zb_buf_clear(struct zb_buf *b);

/* ------------------------------------------------------------------ */
/* field lists (expanded shell words)                                 */
/* ------------------------------------------------------------------ */

struct zb_fields {
    char **v;
    int n;
    int cap;
};

void zb_fields_init(struct zb_fields *f);
void zb_fields_free(struct zb_fields *f);
/* Takes ownership of s. */
int zb_fields_push(struct zb_fields *f, char *s);

/* ------------------------------------------------------------------ */
/* console capture / RAM-file redirection sinks                       */
/* ------------------------------------------------------------------ */

struct zb_capture {
    struct zb_buf buf;
};

void zb_capture_begin(struct zb_capture *c);
char *zb_capture_end(struct zb_capture *c, size_t *len, int *oom);

/* Input stream for commands in a pipeline or script. */
struct zb_ctx {
    const char *in;
    size_t in_len;
    size_t in_pos;
};

/* ------------------------------------------------------------------ */
/* shell state                                                        */
/* ------------------------------------------------------------------ */

struct zb_var {
    char *name;
    char *value;
    struct zb_var *next;
};

struct zb_func {
    char *name;
    char *body;
    struct zb_func *next;
};

struct zb_ramfile {
    char *name;
    char *data;
    size_t len;
    size_t cap;
    struct zb_ramfile *next;
    int dev_null;               /* /dev/null: writes are discarded */
    struct vfs_node *vfs_node;  /* non-NULL when writes go to the shared VFS */
    uint64_t vfs_offset;
};

/* RAM overlay directory (temporary; VFS remains read-only). */
struct zb_ramdir {
    char *name;
    struct zb_ramdir *next;
};

struct zb_local {
    char *name;
    char *old_value; /* NULL when had_old == 0 */
    int had_old;
    struct zb_local *next;
};

struct zb_frame {
    struct zb_local *locals;
    struct zb_frame *prev;
};

struct zb_pos {
    char **items;
    int count;
};

enum {
    ZB_FLOW_NONE = 0,
    ZB_FLOW_BREAK,
    ZB_FLOW_CONTINUE,
    ZB_FLOW_RETURN,
    ZB_FLOW_EXIT
};

struct zbash {
    struct zb_var *vars;
    struct zb_func *funcs;
    struct zb_ramfile *files;
    struct zb_ramdir *dirs;
    struct zb_frame *frame;
    struct zb_pos pos;
    int last_status;
    int pipefail;
    int errexit;
    int nounset;
    int errexit_suppress;
    int flow;
    int flow_level;
    int flow_status;
    int function_depth;
    int source_depth;
    const char *argv0;
    char cwd[ZEROS_PATH_MAX];
    int last_subst_status;
    zbash_command_cb cmd_cb;
    void *cmd_ud;
    zbash_input_fn input_fn;
    void *input_ud;
};

/* variables */
const char *zb_var_get(struct zbash *sh, const char *name);
int zb_var_set(struct zbash *sh, const char *name, const char *value);
int zb_var_setn(struct zbash *sh, const char *name, size_t nlen, const char *value);
int zb_var_unset(struct zbash *sh, const char *name);

/* positional parameters */
int zb_pos_set(struct zbash *sh, int argc, char **argv);
void zb_pos_clear(struct zbash *sh);
void zb_pos_free(struct zb_pos *p);

/* functions */
struct zb_func *zb_func_find(struct zbash *sh, const char *name);
int zb_func_set(struct zbash *sh, const char *name, const char *body);

/* RAM files and directories (temporary shell storage) over read-only VFS */
enum zb_path_kind {
    ZB_PATH_NONE = 0,
    ZB_PATH_RAM_FILE,
    ZB_PATH_RAM_DIR,
    ZB_PATH_VFS_FILE,
    ZB_PATH_VFS_DIR
};

enum zb_fs_result {
    ZB_FS_OK = 0,
    ZB_FS_ERR_NOTFOUND = -1,
    ZB_FS_ERR_EXISTS = -2,
    ZB_FS_ERR_ISDIR = -3,
    ZB_FS_ERR_NOTDIR = -4,
    ZB_FS_ERR_NOTEMPTY = -5,
    ZB_FS_ERR_ROFS = -6,
    ZB_FS_ERR_NOMEM = -7,
    ZB_FS_ERR_INVAL = -8,
    ZB_FS_ERR_NEED_R = -9,
    ZB_FS_ERR_SAME = -10
};

struct zb_ramfile *zb_file_find(struct zbash *sh, const char *name);
int zb_file_open(struct zbash *sh, const char *name, int truncate,
                 struct zb_ramfile **out);
int zb_file_putc(struct zb_ramfile *f, char c);
int zb_file_append(struct zb_ramfile *f, const char *data, size_t len);
void zb_file_clear(struct zb_ramfile *f);
int zb_input_read(struct zbash *sh, const char *name, char **out, size_t *len,
                  int *is_dir);
int zb_input_exists(struct zbash *sh, const char *name, int *is_dir);
int zb_path_resolve(struct zbash *sh, const char *name, char *out, size_t cap);
enum zb_path_kind zb_path_kind_abs(struct zbash *sh, const char *path);
int zb_dir_list(struct zbash *sh, const char *abs_dir, struct zb_fields *out);
int zb_is_dir_abs(struct zbash *sh, const char *path);
int zb_mkdir(struct zbash *sh, const char *name, int parents);
int zb_rm(struct zbash *sh, const char *name, int recursive);
int zb_rmdir(struct zbash *sh, const char *name);
int zb_touch(struct zbash *sh, const char *name);
int zb_cp(struct zbash *sh, const char *src, const char *dst, int recursive);
int zb_mv(struct zbash *sh, const char *src, const char *dst);

/* local variable frames */
void zb_frame_push(struct zbash *sh);
void zb_frame_pop(struct zbash *sh);
int zb_local_set(struct zbash *sh, const char *name, const char *value);
void zb_frame_restore(struct zbash *sh, struct zb_frame *frame);

/* low-level persistent string helpers */
char *zb_strdup(const char *s);
char *zb_strndup(const char *s, size_t n);

int zb_is_name_start(char c);
int zb_is_name_char(char c);
int zb_is_ifs(char c);
int zb_is_blank(char c);
int zb_parse_int(const char *s, int64_t *out);

/* ------------------------------------------------------------------ */
/* parser                                                             */
/* ------------------------------------------------------------------ */

enum {
    ZB_N_SIMPLE = 1,
    ZB_N_SEQ,
    ZB_N_AND,
    ZB_N_OR,
    ZB_N_PIPE,
    ZB_N_IF,
    ZB_N_WHILE,
    ZB_N_FOR,
    ZB_N_FUNC,
    ZB_N_GROUP,
    ZB_N_SUBSHELL,
    ZB_N_CASE,
    ZB_N_ARITH,
    ZB_N_FOR_ARITH
};

struct zb_case_item {
    char **pats;
    int npats;
    struct zb_node *body;
    struct zb_case_item *next;
};

enum {
    ZB_REDIR_OUT = 1,
    ZB_REDIR_APPEND,
    ZB_REDIR_IN,
    ZB_REDIR_HERESTR,
    ZB_REDIR_HEREDOC,
    ZB_REDIR_ERR,
    ZB_REDIR_ERR_APPEND,
    ZB_REDIR_ERR_TO_OUT,
    ZB_REDIR_BOTH
};

struct zb_redir {
    int type;
    int quoted;
    char *word;
    struct zb_redir *next;
};

struct zb_node {
    int type;
    struct zb_node *a;
    struct zb_node *b;
    struct zb_node *c;
    struct zb_node *next;
    char **words;
    int nwords;
    char *name;
    char *body_text; /* functions: raw source of the body */
    char *word;      /* case: raw word expression; arith: raw expression */
    char *arith_a;   /* C-style for: init expression */
    char *arith_b;   /* C-style for: condition expression */
    char *arith_c;   /* C-style for: step expression */
    struct zb_case_item *cases;
    struct zb_redir *redirs;
    int flag; /* pipeline: negated; while: until */
};

/* Returns ZBASH_OK, ZBASH_ERROR or ZBASH_INCOMPLETE. */
int zb_parse(const char *src, struct zb_arena *arena, struct zb_node **out,
             char *err, size_t errlen);

/* ------------------------------------------------------------------ */
/* expansion                                                          */
/* ------------------------------------------------------------------ */

/* Expand one raw word. split=1 performs unquoted word splitting. */
int zb_expand_fields(struct zbash *sh, const char *raw, int split,
                     struct zb_fields *out);
/* Expand one raw word without splitting (assignments, redirection names). */
int zb_expand_plain(struct zbash *sh, const char *raw, struct zb_buf *out);
/* Expand a shell pattern: quote removal plus expansions, with glob
 * metacharacters from quoted text or escapes kept literal. */
int zb_expand_pattern(struct zbash *sh, const char *raw, struct zb_buf *out);

/* Bash-style pattern matching (glob syntax). Returns 1 on match. */
int zb_pat_match(const char *pat, const char *str, int fold);
int zb_pat_match_n(const char *pat, size_t pat_len,
                   const char *str, size_t str_len, int fold);
int zb_pat_has_glob(const char *pat);
/* Evaluate an integer arithmetic expression for $((...)). */
int zb_eval_arith(struct zbash *sh, const char *expr, size_t len, int64_t *out);

/* ------------------------------------------------------------------ */
/* execution                                                          */
/* ------------------------------------------------------------------ */

int zb_exec_node(struct zbash *sh, struct zb_ctx *ctx, struct zb_node *n);
int zb_eval_ctx(struct zbash *sh, const char *src, struct zb_ctx *ctx,
                int *incomplete);
/* Run src with stdout captured; returns malloc'ed string and last status. */
char *zb_capture_source(struct zbash *sh, const char *src, size_t *len,
                        int *status);
int zb_call_function(struct zbash *sh, struct zb_ctx *ctx, const char *name,
                     int argc, char **argv);
void zb_clear_flow(struct zbash *sh);
const char *zb_flow_name(int flow);

/* ------------------------------------------------------------------ */
/* builtins                                                           */
/* ------------------------------------------------------------------ */

/* Returns -1 when argv[0] is not a builtin. */
int zb_run_builtin(struct zbash *sh, struct zb_ctx *ctx, int argc, char **argv);
int u_basename_dirname(int argc, char **argv, int want_dirname);
int u_seq(int argc, char **argv);

#endif
