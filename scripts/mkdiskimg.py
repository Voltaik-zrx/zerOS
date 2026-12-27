#!/usr/bin/env python3
"""Wrap a Zerofs image into a raw disk image with an MBR partition table.

Layout (512-byte sectors):
  sector 0: MBR with one partition entry (type 0x83, start LBA 1)
  sector 1..: the Zerofs image bytes, zero padded to the disk size
"""
import struct
import sys
from pathlib import Path

SECTOR = 512
TOTAL_SECTORS = 128  # 64 KiB disk


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit("usage: mkdiskimg.py OUTPUT ZEROFS_IMAGE")
    out = Path(sys.argv[1])
    img = Path(sys.argv[2]).read_bytes()

    max_len = (TOTAL_SECTORS - 1) * SECTOR
    if len(img) > max_len:
        sys.exit(f"mkdiskimg: Zerofs image too large: {len(img)} > {max_len}")

    buf = bytearray(SECTOR * TOTAL_SECTORS)

    # Partition 1: not bootable, type 0x83 (Linux), start LBA 1.
    part = bytearray(16)
    part[0] = 0x00
    part[1] = 0xFF  # CHS start: unused/invalid marker
    part[2] = 0xFF
    part[3] = 0xFF
    part[4] = 0x83
    part[5] = 0xFF  # CHS end: unused/invalid marker
    part[6] = 0xFF
    part[7] = 0xFF
    struct.pack_into("<II", part, 8, 1, TOTAL_SECTORS - 1)
    buf[0x1BE:0x1CE] = part
    buf[510:512] = b"\x55\xAA"

    buf[SECTOR:SECTOR + len(img)] = img

    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(buf)
    print(
        f"diskimg: {TOTAL_SECTORS} sectors ({TOTAL_SECTORS * SECTOR} bytes), "
        f"partition 1 type 0x83 start=1 len={TOTAL_SECTORS - 1}, "
        f"zerofs {len(img)} bytes -> {out}"
    )


if __name__ == "__main__":
    main()
