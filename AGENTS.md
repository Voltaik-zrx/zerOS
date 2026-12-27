# ZerOS project instructions

## Change, test, commit

- Make one small, reviewable change at a time.
- After each behavior or ABI change, run the relevant test before starting another change. For kernel, VFS, process, syscall, memory, driver, or userland changes, run `make test`.
- If a test fails, fix the cause and rerun the test before proceeding.
- Commit each passing change slice immediately. Do not include unrelated or untested work in that commit.
- Keep syscall numbers, user-visible structures, and flags documented in `docs/ARCHITECTURE.md` when they change.
- Report a feature as working only when its relevant test passes. Keep the next unfinished phase in `docs/ROADMAP.md`.

## Current next phase

Caught handlers, kernel-owned `sigreturn` context, pending delivery, wait interruption, and `kill(0/-pgid, sig)` have ring-3 tests. Foreground terminal ownership, Ctrl+C routing, and foreground `sh` command/pipeline handoff are in place. Next define SIGTSTP/SIGCONT stop/continue state and shell `fg`/`bg` job control. Keep unrelated `zbash` migration out. Commit each passing slice.
