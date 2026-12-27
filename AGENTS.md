# ZerOS project instructions

## Change, test, commit

- Make one small, reviewable change at a time.
- After each behavior or ABI change, run the relevant test before starting another change. For kernel, VFS, process, syscall, memory, driver, or userland changes, run `make test`.
- If a test fails, fix the cause and rerun the test before proceeding.
- Commit each passing change slice immediately. Do not include unrelated or untested work in that commit.
- Keep syscall numbers, user-visible structures, and flags documented in `docs/ARCHITECTURE.md` when they change.
- Report a feature as working only when its relevant test passes. Keep the next unfinished phase in `docs/ROADMAP.md`.

## Current next phase

Caught handlers, kernel-owned `sigreturn` context, pending delivery, and interruption of waitpid/pipe/console waits have a ring-3 tested slice. Next add process-group signal delivery and foreground terminal ownership, then shell Ctrl+C/job-control integration. Keep unrelated `zbash` migration out. Commit each passing slice.
