#ifndef ZEROX_ZRWFS_H
#define ZEROX_ZRWFS_H

#include <zerox/types.h>

/* Writable disk filesystem format (ZRWFS1), 512-byte sectors.
 *
 * LBA 0       superblock:
 *               u8  magic[8] = "ZRWFS1\0\0"
 *               u32 version = 1
 *               u32 block_size = 512
 *               u32 total_blocks
 *               u32 entry_count = 16
 *               u32 entry_sectors = 7
 *               u32 data_start = 3
 *               u32 entry_table_lba = 1
 *               u32 entry_table_sectors = 2
 * LBA 1..2    entry table, 16 x 48 bytes:
 *               u8  name[32] (NUL-terminated)
 *               u32 type (0 free, 1 file)
 *               i32 parent (-1 for mount root)
 *               u32 size
 *               u32 reserved
 * LBA 3..114  fixed data slots, 7 sectors (3584 bytes) per entry
 */
#define ZRWFS_MAGIC "ZRWFS1\0\0"
#define ZRWFS_VERSION 1u
#define ZRWFS_BLOCK_SIZE 512u
#define ZRWFS_ENTRY_COUNT 16u
#define ZRWFS_ENTRY_SECTORS 7u
#define ZRWFS_DATA_START 3u
#define ZRWFS_ENTRY_TABLE_LBA 1u
#define ZRWFS_ENTRY_TABLE_SECTORS 2u
#define ZRWFS_ENTRY_SIZE 48u
#define ZRWFS_FILE_MAX (ZRWFS_ENTRY_SECTORS * ZRWFS_BLOCK_SIZE)
#define ZRWFS_MIN_BLOCKS (ZRWFS_DATA_START + ZRWFS_ENTRY_COUNT * ZRWFS_ENTRY_SECTORS)
#define ZRWFS_MAX_BLOCKS 512u

#endif
