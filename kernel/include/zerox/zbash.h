#ifndef ZEROX_ZBASH_H
#define ZEROX_ZBASH_H

#include <zerox/types.h>

/*
 * zbash - a small Bash-compatible shell language interpreter for ZerOS.
 *
 * The interpreter is process-free: commands, pipelines and redirections are
 * executed in-kernel through builtins and a RAM-file store.  It is designed so
 * the same language core can be moved into userland once syscalls/VFS exist.
 */

#define ZBASH_OK          0
#define ZBASH_ERROR       1
#define ZBASH_INCOMPLETE  2

struct zbash;

/* Fallback command hook for commands that are not zbash builtins. */
typedef int (*zbash_command_cb)(void *user, int argc, char **argv);
/* Return value for "not found" from the hook. */
#define ZBASH_CMD_NOT_FOUND (-1)

/* Interactive line-input hook for `read` when no redirect/pipeline data is
 * available. Should NUL-terminate buf, return its length, or -1 on cancel/EOF. */
typedef int (*zbash_input_fn)(void *user, char *buf, size_t cap);

struct zbash *zbash_create(void);
void zbash_destroy(struct zbash *sh);

/*
 * Parse and execute source in the current shell state.
 * Returns ZBASH_OK, ZBASH_INCOMPLETE (more input needed; nothing executed)
 * or ZBASH_ERROR (syntax error already reported).
 */
int zbash_eval(struct zbash *sh, const char *source, int *incomplete);

/* Exit status of the last command. */
int zbash_status(const struct zbash *sh);
void zbash_set_command_cb(struct zbash *sh, zbash_command_cb cb, void *user);
void zbash_set_input_cb(struct zbash *sh, zbash_input_fn fn, void *user);

/*
 * Complete a filesystem word for the interactive line editor.  Writes the
 * replacement word into out; returns 0 no match, 1 single match, 2 ambiguous
 * (candidates printed to console), 3 ambiguous with extended common prefix.
 */
int zbash_complete_path(struct zbash *sh, const char *word, char *out,
                        size_t cap, int *is_dir);

#endif
