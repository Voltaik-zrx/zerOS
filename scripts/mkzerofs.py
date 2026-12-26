#!/usr/bin/env python3
"""Pack a directory tree into a read-only Zerofs initramfs image.

Format (little-endian):
  magic[8] = "ZEROFS1\\0"
  u32 version = 1
  u32 entries
  repeated entries: u32 type (1 dir, 2 file), u32 path_len, u32 data_len,
                    path bytes (no NUL, starts with '/'), file data bytes
"""
import struct
import sys
from pathlib import Path

MAGIC = b"ZEROFS1\x00"
DIR = 1
FILE = 2
PATH_MAX = 128


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit("usage: mkzerofs.py OUTPUT ROOT")
    out = Path(sys.argv[1])
    root = Path(sys.argv[2])
    if not root.is_dir():
        sys.exit(f"mkzerofs: root is not a directory: {root}")

    dirs: list[str] = []
    files: list[tuple[str, bytes]] = []
    for p in sorted(root.rglob("*")):
        rel = "/" + p.relative_to(root).as_posix()
        if p.is_dir():
            dirs.append(rel)
        elif p.is_file():
            files.append((rel, p.read_bytes()))
    dirs.sort()
    files.sort(key=lambda item: item[0])

    entries: list[tuple[int, bytes, bytes]] = []
    for path in dirs:
        entries.append((DIR, path.encode("utf-8"), b""))
    for path, data in files:
        entries.append((FILE, path.encode("utf-8"), data))

    buf = bytearray()
    buf += MAGIC
    buf += struct.pack("<II", 1, len(entries))
    for typ, path, data in entries:
        if not path.startswith(b"/") or len(path) > PATH_MAX or b"\x00" in path:
            sys.exit(f"mkzerofs: invalid path: {path!r}")
        buf += struct.pack("<III", typ, len(path), len(data))
        buf += path
        buf += data

    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(buf)
    print(
        f"zerofs: {len(dirs)} dirs, {len(files)} files, "
        f"{len(entries)} entries, {len(buf)} bytes -> {out}"
    )


if __name__ == "__main__":
    main()
