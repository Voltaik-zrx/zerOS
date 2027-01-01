# ZerOS project instructions

## Change, test, commit

- Make one small, reviewable change at a time.
- After each behavior or ABI change, run the relevant test before starting another change. For kernel, VFS, process, syscall, memory, driver, or userland changes, run `make test`.
- If a test fails, fix the cause and rerun the test before proceeding.
- Commit each passing change slice immediately. Do not include unrelated or untested work in that commit.
- Keep syscall numbers, user-visible structures, and flags documented in `docs/ARCHITECTURE.md` when they change.
- Report a feature as working only when its relevant test passes. Keep the next unfinished phase in `docs/ROADMAP.md`.

## Current next phase

Caught handlers, kernel-owned `sigreturn` context, pending delivery, process-group signals, terminal ownership, Ctrl+Z, and `/bin/sh` `jobs`/`fg`/`bg`/`&` job control are in place with QEMU coverage. User `mount` syscall and utility plus MBR multi-partition mounting are in place. GPT header/table CRC parsing and QEMU mount coverage are in place. Read-only `/proc/uptime`, `/proc/meminfo`, and `/proc/partitions` nodes are implemented and covered by the ring-3 QEMU test. Writable `/tmp` ramfs now supports `O_CREAT`, `O_TRUNC`, append, and file reads/writes with a 1 MiB per-file bound. Primary ATA now uses PCI bus-master DMA on IRQ14 with a PIO fallback, covered by the QEMU `disktest`. A 64 KiB `/dev/ram0` RAM disk (byte device plus sector API) is implemented and covered by the ring-3 QEMU test. The block-device layer now registers `ram0`, `ata0` and `ata1` with bounds-checked sector I/O and a RAM-disk self-test; Zerofs disk mounts read through it. A writable ZRWFS disk filesystem (16 files, 3584 bytes each, fixed slots, pass-through writes) is selectable by mount magic and enforces a single writable mount per partition (`-ZE_BUSY`). Writable ramfs supports `unlink` and same-directory `rename` with open-fd safety. SystemZ supports `/proc/cmdline` `systemz.recovery=1` recovery boot (`make recovery-iso`) and paged `systemz journal PAGE`. ZRWFS now supports `unlink` and same-directory `rename` with persistent metadata updates and open-fd slot pinning, covered by the ring-3 QEMU test. Next: ZRWFS subdirectories and atomic metadata updates; SystemZ UNIX-socket/FIFO IPC, parallel boot, richer recovery commands. Commit each passing slice.
