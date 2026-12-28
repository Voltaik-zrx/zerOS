/*
 * Partition mounting dispatch: inspect the first sector through the block
 * layer and hand the partition to the matching filesystem parser.
 */

#include <zerox/vfs.h>
#include <zerox/ata.h>
#include <zerox/block.h>
#include <zerox/string.h>
#include <zeros/syscall.h>

int vfs_mount_partition(int drive, int partition, const char *mountpoint)
{
    if (drive < 0 || drive >= ATA_MAX_DRIVES || partition < 1 ||
        partition > ATA_MAX_PARTITIONS || mountpoint == NULL) {
        return -ZE_INVAL;
    }
    uint32_t lba = 0;
    uint32_t sectors = 0;
    uint8_t type = 0;
    if (ata_get_partition(drive, partition - 1, &lba, &sectors, &type) != 0) {
        return -ZE_NOENT;
    }
    if (type == 0x05 || type == 0x0F || type == 0xEE) {
        return -ZE_INVAL;
    }
    char block_name[BLOCK_NAME_MAX] = "ata0";
    block_name[3] = (char)('0' + drive);
    struct block_device *dev = block_find(block_name);
    if (dev == NULL) {
        return -ZE_NOENT;
    }
    uint8_t head[BLOCK_SECTOR_SIZE];
    if (block_read(dev, lba, 1, head) != 0) {
        return -ZE_IO;
    }
    if (memcmp(head, "ZEROFS1\0", 8) == 0) {
        return zerofs_mount_disk(drive, lba, sectors, mountpoint);
    }
    if (memcmp(head, "ZRWFS1\0\0", 8) == 0) {
        return zrwfs_mount_disk(drive, lba, sectors, mountpoint);
    }
    return -ZE_INVAL;
}
