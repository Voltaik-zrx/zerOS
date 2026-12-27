#!/usr/bin/env python3
"""Wrap a Zerofs image into a raw disk image with an MBR partition table.

Layout (512-byte sectors):
  sector 0: MBR with two type-0x83 entries
  sector 1..127 and 128..254: independent copies of the Zerofs image
  sector 255: reserved for the ATA write/read self-test
"""
import struct
import sys
from pathlib import Path

SECTOR = 512
TOTAL_SECTORS = 256  # 128 KiB disk
PARTITION_SECTORS = 127


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit("usage: mkdiskimg.py OUTPUT ZEROFS_IMAGE")
    out = Path(sys.argv[1])
    img = Path(sys.argv[2]).read_bytes()

    max_len = PARTITION_SECTORS * SECTOR
    if len(img) > max_len:
        sys.exit(f"mkdiskimg: Zerofs image too large: {len(img)} > {max_len}")

    buf = bytearray(SECTOR * TOTAL_SECTORS)

    for index, start_lba in enumerate((1, 128)):
        part = bytearray(16)
        part[0] = 0x00
        part[1:4] = b"\xff\xff\xff"  # CHS unused
        part[4] = 0x83
        part[5:8] = b"\xff\xff\xff"
        struct.pack_into("<II", part, 8, start_lba, PARTITION_SECTORS)
        entry_off = 0x1BE + index * 16
        buf[entry_off:entry_off + 16] = part
    buf[510:512] = b"\x55\xAA"

    buf[SECTOR:SECTOR + len(img)] = img
    second_off = 128 * SECTOR
    buf[second_off:second_off + len(img)] = img

    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(buf)
    print(
        f"diskimg: {TOTAL_SECTORS} sectors ({TOTAL_SECTORS * SECTOR} bytes), "
        f"partition 1 type 0x83 start=1 len={PARTITION_SECTORS}, "
        f"partition 2 type 0x83 start=128 len={PARTITION_SECTORS}, "
        f"zerofs {len(img)} bytes -> {out}"
    )


if __name__ == "__main__":
    main()
