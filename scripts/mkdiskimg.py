#!/usr/bin/env python3
"""Wrap a Zerofs image into a raw disk image with an MBR partition table.

Layout (512-byte sectors):
  sector 0: MBR with three type-0x83 entries (partition 3 is ZRWFS)
  sector 1..127 and 128..254: independent copies of the Zerofs image
  sector 255: reserved for the ATA write/read self-test
  sector 256..382: empty writable ZRWFS partition
"""
import struct
import sys
import uuid
import zlib
from pathlib import Path

SECTOR = 512
TOTAL_SECTORS = 384  # 192 KiB disk
PARTITION_SECTORS = 127
RWFS_START = 256


def main() -> None:
    if len(sys.argv) not in (3, 4) or (len(sys.argv) == 4 and sys.argv[3] != "--gpt"):
        sys.exit("usage: mkdiskimg.py OUTPUT ZEROFS_IMAGE [--gpt]")
    out = Path(sys.argv[1])
    img = Path(sys.argv[2]).read_bytes()
    buf = bytearray(SECTOR * TOTAL_SECTORS)
    if len(sys.argv) == 4:
        if len(img) > PARTITION_SECTORS * SECTOR:
            sys.exit(f"mkdiskimg: Zerofs image too large: {len(img)}")
        entries = bytearray(128 * 128)
        entry = memoryview(entries)[:128]
        entry[0:16] = uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4").bytes_le
        entry[16:32] = uuid.UUID("9f7b55e0-7f95-4bd9-a25f-a01c8975a909").bytes_le
        struct.pack_into("<QQQ", entry, 32, 34, 160, 0)
        name = "ZerOS data".encode("utf-16le")
        entry[56:56 + len(name)] = name
        entries_crc = zlib.crc32(entries) & 0xFFFFFFFF
        buf[0x1BE + 4] = 0xEE
        buf[0x1BE + 8:0x1BE + 16] = struct.pack("<II", 1, TOTAL_SECTORS - 1)
        buf[510:512] = b"\x55\xAA"
        buf[2 * SECTOR:34 * SECTOR] = entries
        buf[223 * SECTOR:255 * SECTOR] = entries

        def make_header(current: int, backup: int, entries_lba: int) -> bytes:
            header = bytearray(SECTOR)
            header[:8] = b"EFI PART"
            struct.pack_into("<II", header, 8, 0x00010000, 92)
            struct.pack_into("<QQQQ", header, 24, current, backup, 34, 222)
            header[56:72] = uuid.UUID("4519eeb2-20c5-49bc-9725-433c657aa012").bytes_le
            struct.pack_into("<QIII", header, 72, entries_lba, 128, 128, entries_crc)
            struct.pack_into("<I", header, 16, zlib.crc32(header[:92]) & 0xFFFFFFFF)
            return bytes(header)

        buf[SECTOR:2 * SECTOR] = make_header(1, 255, 2)
        buf[255 * SECTOR:256 * SECTOR] = make_header(255, 1, 223)
        data_off = 34 * SECTOR
        buf[data_off:data_off + len(img)] = img
        layout = "GPT partition 1 start=34 len=127 (primary+backup tables)"
    else:
        max_len = PARTITION_SECTORS * SECTOR
        if len(img) > max_len:
            sys.exit(f"mkdiskimg: Zerofs image too large: {len(img)} > {max_len}")
        for index, start_lba in enumerate((1, 128)):
            part = bytearray(16)
            part[0] = 0x00
            part[1:4] = b"\xff\xff\xff"  # CHS unused
            part[4] = 0x83
            part[5:8] = b"\xff\xff\xff"
            struct.pack_into("<II", part, 8, start_lba, PARTITION_SECTORS)
            entry_off = 0x1BE + index * 16
            buf[entry_off:entry_off + 16] = part
        rw_part = bytearray(16)
        rw_part[4] = 0x83
        rw_part[5:8] = b"\xff\xff\xff"
        struct.pack_into("<II", rw_part, 8, RWFS_START, PARTITION_SECTORS)
        buf[0x1BE + 2 * 16:0x1BE + 3 * 16] = rw_part
        buf[510:512] = b"\x55\xAA"
        buf[SECTOR:SECTOR + len(img)] = img
        second_off = 128 * SECTOR
        buf[second_off:second_off + len(img)] = img
        rw_sb = bytearray(SECTOR)
        struct.pack_into("<8sIIIIIIII", rw_sb, 0, b"ZRWFS1\0\0", 1, SECTOR,
                         PARTITION_SECTORS, 16, 7, 3, 1, 2)
        rw_off = RWFS_START * SECTOR
        buf[rw_off:rw_off + SECTOR] = rw_sb
        layout = (f"MBR partitions 1 start=1 len={PARTITION_SECTORS}, "
                  f"2 start=128 len={PARTITION_SECTORS}, "
                  f"3 start={RWFS_START} len={PARTITION_SECTORS} (ZRWFS)")

    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(buf)
    print(
        f"diskimg: {TOTAL_SECTORS} sectors ({TOTAL_SECTORS * SECTOR} bytes), "
        f"{layout}, zerofs {len(img)} bytes -> {out}"
    )


if __name__ == "__main__":
    main()
