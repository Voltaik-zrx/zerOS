#ifndef ZEROX_RAMDISK_H
#define ZEROX_RAMDISK_H

#include <zerox/types.h>

#define RAMDISK_SECTORS 128
#define RAMDISK_SECTOR_SIZE 512
#define RAMDISK_SIZE ((uint64_t)RAMDISK_SECTORS * RAMDISK_SECTOR_SIZE)

/* Fixed-size volatile RAM disk exposed as /dev/ram0 and sector access. */
uint32_t ramdisk_sector_count(void);
int ramdisk_read_sectors(uint32_t lba, uint32_t count, void *buf);
int ramdisk_write_sectors(uint32_t lba, uint32_t count, const void *buf);

/* Byte-level device access; returns bytes transferred or -ZE_* on error. */
int64_t ramdisk_read(uint64_t off, void *buf, size_t len);
int64_t ramdisk_write(uint64_t off, const void *buf, size_t len);
void ramdisk_clear(void);

#endif
