# ZerOS project instructions

## Change, test, commit

- Make one small, reviewable change at a time.
- After each behavior or ABI change, run the relevant test before starting another change. For kernel, VFS, process, syscall, memory, driver, or userland changes, run `make test`.
- If a test fails, fix the cause and rerun the test before proceeding.
- Commit each passing change slice immediately. Do not include unrelated or untested work in that commit.
- Keep syscall numbers, user-visible structures, and flags documented in `docs/ARCHITECTURE.md` when they change.
- Report a feature as working only when its relevant test passes. Keep the next unfinished phase in `docs/ROADMAP.md`.

## Current next phase

Signal defaults/ignore, PID-directed `kill`, and process-group/session syscalls have a ring-3 tested first slice. Next implement caught user handlers with a safe return frame plus pending signal/wakeup behavior and group delivery. Keep terminal job control out until terminal ownership is defined. Do not move `zbash` out of the kernel in the same change. Commit each passing slice.
