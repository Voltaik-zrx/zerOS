/*
 * Uniform block-device layer over the ATA driver and the RAM disk.
 *
 * Every device exposes 512-byte sectors and bounds-checked read/write calls.
 * Backend errors are normalized to -ZE_IO; invalid ranges are -ZE_INVAL.
 */

#include <zerox/block.h>
#include <zerox/ata.h>
#include <zerox/ramdisk.h>
#include <zerox/kprintf.h>
#include <zerox/string.h>
#include <zeros/syscall.h>

static struct block_device devices[BLOCK_MAX_DEVICES];
static int device_count;

static int block_range_ok(const struct block_device *dev, uint32_t lba,
                          uint32_t count)
{
    if (dev == NULL || (lba >= dev->sectors && count != 0)) {
        return 0;
    }
    return count <= dev->sectors - lba;
}

static int ramdisk_block_read(void *ctx, uint32_t lba, uint32_t count,
                              void *buf)
{
    UNUSED(ctx);
    return ramdisk_read_sectors(lba, count, buf) == 0 ? 0 : -1;
}

static int ramdisk_block_write(void *ctx, uint32_t lba, uint32_t count,
                               const void *buf)
{
    UNUSED(ctx);
    return ramdisk_write_sectors(lba, count, buf) == 0 ? 0 : -1;
}

static int ata_block_read(void *ctx, uint32_t lba, uint32_t count, void *buf)
{
    int drive = (int)(uintptr_t)ctx;
    uint8_t *out = (uint8_t *)buf;
    for (uint32_t done = 0; done < count; ) {
        uint32_t chunk = count - done;
        if (chunk > 128) {
            chunk = 128;      /* ATA sector count register is 8-bit */
        }
        if (ata_read_sectors(drive, lba + done, (uint8_t)chunk,
                             out + (size_t)done * BLOCK_SECTOR_SIZE) != 0) {
            return -1;
        }
        done += chunk;
    }
    return 0;
}

static int ata_block_write(void *ctx, uint32_t lba, uint32_t count,
                           const void *buf)
{
    int drive = (int)(uintptr_t)ctx;
    const uint8_t *in = (const uint8_t *)buf;
    for (uint32_t done = 0; done < count; ) {
        uint32_t chunk = count - done;
        if (chunk > 128) {
            chunk = 128;
        }
        if (ata_write_sectors(drive, lba + done, (uint8_t)chunk,
                              in + (size_t)done * BLOCK_SECTOR_SIZE) != 0) {
            return -1;
        }
        done += chunk;
    }
    return 0;
}

static int register_device(const char *name, uint32_t sectors,
                           int (*read)(void *, uint32_t, uint32_t, void *),
                           int (*write)(void *, uint32_t, uint32_t,
                                        const void *),
                           void *ctx)
{
    if (device_count >= BLOCK_MAX_DEVICES || strlen(name) >= BLOCK_NAME_MAX) {
        return -1;
    }
    struct block_device *dev = &devices[device_count++];
    memset(dev, 0, sizeof(*dev));
    strcpy(dev->name, name);
    dev->sectors = sectors;
    dev->read = read;
    dev->write = write;
    dev->ctx = ctx;
    return 0;
}

static void block_self_test(void)
{
    struct block_device *ram = block_find("ram0");
    if (ram == NULL || ram->sectors < 16) {
        return;
    }
    uint32_t lba = ram->sectors - 1;
    uint8_t saved[BLOCK_SECTOR_SIZE];
    uint8_t pattern[BLOCK_SECTOR_SIZE];
    uint8_t verify[BLOCK_SECTOR_SIZE];
    memset(saved, 0, sizeof(saved));
    memset(pattern, 0xA5, sizeof(pattern));
    if (block_read(ram, lba, 1, saved) == 0 &&
        block_write(ram, lba, 1, pattern) == 0 &&
        block_read(ram, lba, 1, verify) == 0 &&
        memcmp(pattern, verify, sizeof(verify)) == 0 &&
        memcmp(saved, verify, sizeof(verify)) != 0 &&
        block_write(ram, lba, 1, saved) == 0 &&
        block_read(ram, lba, 1, verify) == 0 &&
        memcmp(saved, verify, sizeof(verify)) == 0) {
        kprintf("[block] ram0 sector read/write self-test ok\n");
    } else {
        kprintf("[block] ram0 sector read/write self-test FAILED\n");
    }
}

void block_init(void)
{
    device_count = 0;
    register_device("ram0", ramdisk_sector_count(), ramdisk_block_read,
                    ramdisk_block_write, NULL);
    for (int d = 0; d < ATA_MAX_DRIVES; d++) {
        struct ata_dev *ata = ata_drive(d);
        if (ata == NULL || !ata->present || ata->atapi ||
            ata->sectors == 0) {
            continue;
        }
        char name[BLOCK_NAME_MAX];
        name[0] = 'a';
        name[1] = 't';
        name[2] = 'a';
        name[3] = (char)('0' + d);
        name[4] = '\0';
        register_device(name, ata->sectors, ata_block_read, ata_block_write,
                        (void *)(uintptr_t)d);
    }

    kprintf("[block] %d devices:", device_count);
    for (int i = 0; i < device_count; i++) {
        kprintf(" %s (%u sectors)", devices[i].name,
                (uint32_t)devices[i].sectors);
    }
    kprintf("\n");
    block_self_test();
}

int block_count(void)
{
    return device_count;
}

struct block_device *block_get(int index)
{
    if (index < 0 || index >= device_count) {
        return NULL;
    }
    return &devices[index];
}

struct block_device *block_find(const char *name)
{
    if (name == NULL) {
        return NULL;
    }
    for (int i = 0; i < device_count; i++) {
        if (strcmp(devices[i].name, name) == 0) {
            return &devices[i];
        }
    }
    return NULL;
}

int block_read(struct block_device *dev, uint32_t lba, uint32_t count,
               void *buf)
{
    if (dev == NULL || dev->read == NULL || (buf == NULL && count != 0) ||
        !block_range_ok(dev, lba, count)) {
        return -ZE_INVAL;
    }
    if (count == 0) {
        return 0;
    }
    return dev->read(dev->ctx, lba, count, buf) == 0 ? 0 : -ZE_IO;
}

int block_write(struct block_device *dev, uint32_t lba, uint32_t count,
                const void *buf)
{
    if (dev == NULL || dev->write == NULL || (buf == NULL && count != 0) ||
        !block_range_ok(dev, lba, count)) {
        return -ZE_INVAL;
    }
    if (count == 0) {
        return 0;
    }
    return dev->write(dev->ctx, lba, count, buf) == 0 ? 0 : -ZE_IO;
}
