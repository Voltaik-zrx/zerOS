#ifndef ZEROX_BLOCK_H
#define ZEROX_BLOCK_H

#include <zerox/types.h>

#define BLOCK_SECTOR_SIZE 512
#define BLOCK_MAX_DEVICES 8
#define BLOCK_NAME_MAX 16

/* A fixed 512-byte-sector block device. Backends receive whole sectors. */
struct block_device {
    char name[BLOCK_NAME_MAX];
    uint32_t sectors;
    int (*read)(void *ctx, uint32_t lba, uint32_t count, void *buf);
    int (*write)(void *ctx, uint32_t lba, uint32_t count, const void *buf);
    void *ctx;
};

/* Register the RAM disk and detected ATA drives, then run a sector
 * read/write self-test on the RAM disk. */
void block_init(void);
int block_count(void);
struct block_device *block_get(int index);
struct block_device *block_find(const char *name);

/* LBA-bounded sector I/O. Return 0 on success, -ZE_* on error. */
int block_read(struct block_device *dev, uint32_t lba, uint32_t count,
               void *buf);
int block_write(struct block_device *dev, uint32_t lba, uint32_t count,
                const void *buf);

#endif
