# ZerOS project instructions

## Change, test, commit

- Make one small, reviewable change at a time.
- After each behavior or ABI change, run the relevant test before starting another change. For kernel, VFS, process, syscall, memory, driver, or userland changes, run `make test`.
- If a test fails, fix the cause and rerun the test before proceeding.
- Commit each passing change slice immediately. Do not include unrelated or untested work in that commit.
- Keep syscall numbers, user-visible structures, and flags documented in `docs/ARCHITECTURE.md` when they change.
- Report a feature as working only when its relevant test passes. Keep the next unfinished phase in `docs/ROADMAP.md`.

## Current next phase

Integrate the tested pipe syscall into the user shell. Parse one pipeline at a time, connect adjacent commands with `pipe` and `dup2`, and close unused endpoints in every child and parent path before waiting. Keep this in userland; do not move `zbash` out of the kernel in the same change. Add ring-3 shell tests for a two-command pipeline, pipeline exit status, and descriptor cleanup. Commit each passing slice.
