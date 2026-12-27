# ZerOS project instructions

## Change, test, commit

- Make one small, reviewable change at a time.
- After each behavior or ABI change, run the relevant test before starting another change. For kernel, VFS, process, syscall, memory, driver, or userland changes, run `make test`.
- If a test fails, fix the cause and rerun the test before proceeding.
- Commit each passing change slice immediately. Do not include unrelated or untested work in that commit.
- Keep syscall numbers, user-visible structures, and flags documented in `docs/ARCHITECTURE.md` when they change.
- Report a feature as working only when its relevant test passes. Keep the next unfinished phase in `docs/ROADMAP.md`.

## Current next phase

Implement real blocking interprocess pipes over the existing fd and scheduler interfaces. Define endpoint lifetime, EOF after the last writer closes, broken-pipe behavior after the last reader closes, bounded-buffer backpressure, and scheduler wakeups before adding shell pipeline execution. Add ring-3 tests for fork/dup endpoint inheritance, empty/full buffer blocking, EOF, and endpoint cleanup. Keep each behavior in its own tested commit.
