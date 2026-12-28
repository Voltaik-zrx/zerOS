#include <zerox/ramdisk.h>
#include <zerox/string.h>
#include <zeros/syscall.h>

static uint8_t ramdisk_data[RAMDISK_SIZE];

static int ramdisk_range_ok(uint32_t lba, uint32_t count)
{
    if (count == 0) {
        return 1;
    }
    if (lba >= RAMDISK_SECTORS || count > RAMDISK_SECTORS - lba) {
        return 0;
    }
    return 1;
}

uint32_t ramdisk_sector_count(void)
{
    return RAMDISK_SECTORS;
}

int ramdisk_read_sectors(uint32_t lba, uint32_t count, void *buf)
{
    if (buf == NULL || !ramdisk_range_ok(lba, count)) {
        return -1;
    }
    memcpy(buf, ramdisk_data + (size_t)lba * RAMDISK_SECTOR_SIZE,
           (size_t)count * RAMDISK_SECTOR_SIZE);
    return 0;
}

int ramdisk_write_sectors(uint32_t lba, uint32_t count, const void *buf)
{
    if (buf == NULL || !ramdisk_range_ok(lba, count)) {
        return -1;
    }
    memcpy(ramdisk_data + (size_t)lba * RAMDISK_SECTOR_SIZE, buf,
           (size_t)count * RAMDISK_SECTOR_SIZE);
    return 0;
}

int64_t ramdisk_read(uint64_t off, void *buf, size_t len)
{
    if (buf == NULL) {
        return -ZE_INVAL;
    }
    if (off >= RAMDISK_SIZE) {
        return 0;
    }
    uint64_t avail = RAMDISK_SIZE - off;
    if ((uint64_t)len > avail) {
        len = (size_t)avail;
    }
    memcpy(buf, ramdisk_data + off, len);
    return (int64_t)len;
}

int64_t ramdisk_write(uint64_t off, const void *buf, size_t len)
{
    if (buf == NULL && len != 0) {
        return -ZE_INVAL;
    }
    if (len == 0) {
        return 0;
    }
    if (off > RAMDISK_SIZE || (uint64_t)len > RAMDISK_SIZE - off) {
        return -ZE_NOSPC;
    }
    memcpy(ramdisk_data + off, buf, len);
    return (int64_t)len;
}

void ramdisk_clear(void)
{
    memset(ramdisk_data, 0, sizeof(ramdisk_data));
}
