/*
 * ATA PIO driver: primary bus, LBA28, polled (no IRQ/DMA yet).
 *
 * The 8259 IRQs 14/15 are not hooked up; reads and writes poll BSY/DRQ with a
 * bounded spin, which is fine for QEMU and small real machines. LBA28
 * addresses up to 128 GiB. Only disks are supported (ATAPI is detected and
 * skipped).
 */

#include <zerox/ata.h>
#include <zerox/io.h>
#include <zerox/string.h>
#include <zerox/kprintf.h>

#define ATA_IO_DATA      0x1F0
#define ATA_IO_ERROR     0x1F1
#define ATA_IO_COUNT     0x1F2
#define ATA_IO_LBA_LO    0x1F3
#define ATA_IO_LBA_MID   0x1F4
#define ATA_IO_LBA_HI    0x1F5
#define ATA_IO_DRIVE     0x1F6
#define ATA_IO_STATUS    0x1F7
#define ATA_IO_COMMAND   0x1F7
#define ATA_ALT_STATUS   0x3F6

#define ATA_ST_ERR       0x01
#define ATA_ST_DRQ       0x08
#define ATA_ST_DF        0x20
#define ATA_ST_RDY       0x40
#define ATA_ST_BSY       0x80

#define ATA_CMD_IDENTIFY       0xEC
#define ATA_CMD_READ_SECTORS   0x20
#define ATA_CMD_WRITE_SECTORS  0x30
#define ATA_CMD_FLUSH_CACHE    0xE7

/* Bounded spin: generous for real hardware, instant under QEMU. */
#define ATA_SPIN_LIMIT 20000000u

static struct ata_dev drives[ATA_MAX_DRIVES];

static uint8_t ata_status(void)
{
    return inb(ATA_IO_STATUS);
}

/* ~400ns wait per spec: 4 reads of the alternate status register. */
static void ata_400ns(void)
{
    for (int i = 0; i < 4; i++) {
        (void)inb(ATA_ALT_STATUS);
    }
}

static int ata_wait_idle(void)
{
    uint32_t spins = ATA_SPIN_LIMIT;
    while (spins-- > 0) {
        uint8_t st = ata_status();
        if (st == 0xFF) {
            return -1;          /* floating bus: no drive attached */
        }
        if (!(st & ATA_ST_BSY)) {
            return (st & ATA_ST_ERR) ? -1 : 0;
        }
    }
    return -1;
}

/* Wait until the controller has data to transfer (or an error). */
static int ata_wait_drq(void)
{
    uint32_t spins = ATA_SPIN_LIMIT;
    while (spins-- > 0) {
        uint8_t st = ata_status();
        if (st == 0xFF) {
            return -1;
        }
        if (st & (ATA_ST_ERR | ATA_ST_DF)) {
            return -1;
        }
        if (!(st & ATA_ST_BSY) && (st & ATA_ST_DRQ)) {
            return 0;
        }
    }
    return -1;
}

static void trim_spaces(char *s, size_t cap)
{
    size_t len = strlen(s);
    while (len > 0 && s[len - 1] == ' ') {
        len--;
    }
    if (len >= cap) {
        len = cap - 1;
    }
    s[len] = '\0';
}

static int ata_identify(int drive)
{
    struct ata_dev *dev = &drives[drive];

    outb(ATA_IO_DRIVE, 0xA0 | (uint8_t)(drive << 4));
    ata_400ns();
    outb(ATA_IO_LBA_MID, 0x00);
    outb(ATA_IO_LBA_HI, 0x00);
    outb(ATA_IO_COMMAND, ATA_CMD_IDENTIFY);
    ata_400ns();

    uint8_t st = ata_status();
    if (st == 0xFF || st == 0x00) {
        return 0;               /* nothing attached on this drive select */
    }
    if (ata_wait_idle() != 0) {
        return 0;
    }

    uint8_t mid = inb(ATA_IO_LBA_MID);
    uint8_t hi = inb(ATA_IO_LBA_HI);
    if (mid == 0x14 && hi == 0xEB) {
        dev->atapi = 1;          /* packet device: detected but not driven */
        dev->present = 1;
        (void)ata_wait_drq();
        uint16_t junk[256];
        for (int i = 0; i < 256; i++) {
            junk[i] = inw(ATA_IO_DATA);
        }
        (void)junk;
        return 1;
    }
    if (mid != 0x00 || hi != 0x00) {
        return 0;               /* not ATA and not ATAPI: skip */
    }
    if (!(ata_status() & ATA_ST_DRQ)) {
        return 0;
    }

    uint16_t id[256];
    for (int i = 0; i < 256; i++) {
        id[i] = inw(ATA_IO_DATA);
    }

    /* Model string: words 27..46, byte-swapped big-endian pairs. */
    for (int w = 0; w < 20; w++) {
        dev->model[w * 2] = (char)(id[27 + w] >> 8);
        dev->model[w * 2 + 1] = (char)(id[27 + w] & 0xFF);
    }
    dev->model[40] = '\0';
    trim_spaces(dev->model, sizeof(dev->model));

    uint32_t lba28 = (uint32_t)id[60] | ((uint32_t)id[61] << 16);
    if (lba28 != 0) {
        dev->sectors = lba28;
    } else {
        dev->sectors = (uint32_t)id[57] | ((uint32_t)id[58] << 16);
    }
    dev->atapi = 0;
    dev->present = 1;
    return 1;
}

void ata_init(void)
{
    int found = 0;
    for (int d = 0; d < ATA_MAX_DRIVES; d++) {
        if (ata_identify(d)) {
            struct ata_dev *dev = &drives[d];
            if (dev->atapi) {
                kprintf("[ata] primary %s: ATAPI device (skipped)\n",
                        d == 0 ? "master" : "slave");
            } else {
                kprintf("[ata] primary %s: \"%s\", %u sectors (LBA28)\n",
                        d == 0 ? "master" : "slave", dev->model,
                        dev->sectors);
                found++;
            }
        }
    }
    if (found == 0) {
        kprintf("[ata] primary bus: no ATA disk found\n");
    }
}

struct ata_dev *ata_drive(int idx)
{
    if (idx < 0 || idx >= ATA_MAX_DRIVES || !drives[idx].present) {
        return NULL;
    }
    return &drives[idx];
}

static int ata_rw_check(int drive, uint32_t lba, uint8_t count,
                        struct ata_dev **dev_out)
{
    struct ata_dev *dev = ata_drive(drive);
    if (dev == NULL || dev->atapi || count == 0) {
        return -1;
    }
    uint64_t end = (uint64_t)lba + (uint64_t)count;
    if (end > 0x10000000ULL ||
        (dev->sectors != 0 && end > (uint64_t)dev->sectors)) {
        return -1;              /* beyond LBA28 or end of medium */
    }
    *dev_out = dev;
    return 0;
}

int ata_read_sectors(int drive, uint32_t lba, uint8_t count, void *buf)
{
    struct ata_dev *dev;
    if (buf == NULL || ata_rw_check(drive, lba, count, &dev) != 0) {
        return -1;
    }
    if (ata_wait_idle() != 0) {
        return -1;
    }
    outb(ATA_IO_DRIVE, 0xE0 | (uint8_t)(drive << 4) |
                       (uint8_t)((lba >> 24) & 0x0F));
    outb(ATA_IO_COUNT, count);
    outb(ATA_IO_LBA_LO, (uint8_t)(lba & 0xFF));
    outb(ATA_IO_LBA_MID, (uint8_t)((lba >> 8) & 0xFF));
    outb(ATA_IO_LBA_HI, (uint8_t)((lba >> 16) & 0xFF));
    outb(ATA_IO_COMMAND, ATA_CMD_READ_SECTORS);

    uint16_t *p = (uint16_t *)buf;
    for (int s = 0; s < count; s++) {
        if (ata_wait_drq() != 0) {
            return -1;
        }
        for (int i = 0; i < 256; i++) {
            p[s * 256 + i] = inw(ATA_IO_DATA);
        }
    }
    (void)dev;
    return 0;
}

int ata_write_sectors(int drive, uint32_t lba, uint8_t count, const void *buf)
{
    struct ata_dev *dev;
    if (buf == NULL || ata_rw_check(drive, lba, count, &dev) != 0) {
        return -1;
    }
    if (ata_wait_idle() != 0) {
        return -1;
    }
    outb(ATA_IO_DRIVE, 0xE0 | (uint8_t)(drive << 4) |
                       (uint8_t)((lba >> 24) & 0x0F));
    outb(ATA_IO_COUNT, count);
    outb(ATA_IO_LBA_LO, (uint8_t)(lba & 0xFF));
    outb(ATA_IO_LBA_MID, (uint8_t)((lba >> 8) & 0xFF));
    outb(ATA_IO_LBA_HI, (uint8_t)((lba >> 16) & 0xFF));
    outb(ATA_IO_COMMAND, ATA_CMD_WRITE_SECTORS);

    const uint16_t *p = (const uint16_t *)buf;
    for (int s = 0; s < count; s++) {
        if (ata_wait_drq() != 0) {
            return -1;
        }
        for (int i = 0; i < 256; i++) {
            outw(ATA_IO_DATA, p[s * 256 + i]);
        }
    }
    if (ata_wait_idle() != 0) {
        return -1;
    }
    /* Commit the write through the drive cache. */
    outb(ATA_IO_COMMAND, ATA_CMD_FLUSH_CACHE);
    ata_400ns();
    if (ata_wait_idle() != 0) {
        return -1;
    }
    (void)dev;
    return 0;
}

int ata_get_partition(int drive, int idx, uint32_t *lba, uint32_t *sectors,
                      uint8_t *type)
{
    static uint8_t mbr[512];
    struct ata_dev *dev = ata_drive(drive);
    if (dev == NULL || dev->atapi || idx < 0 || idx > 3) {
        return -1;
    }
    if (ata_read_sectors(drive, 0, 1, mbr) != 0) {
        return -1;
    }
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) {
        return -1;              /* no valid MBR signature */
    }
    const uint8_t *e = mbr + 0x1BE + (size_t)idx * 16;
    if (e[4] == 0x00) {
        return -1;              /* empty entry */
    }
    if (type != NULL) {
        *type = e[4];
    }
    uint32_t part_lba = (uint32_t)e[8] | ((uint32_t)e[9] << 8) |
                        ((uint32_t)e[10] << 16) | ((uint32_t)e[11] << 24);
    uint32_t part_sectors = (uint32_t)e[12] | ((uint32_t)e[13] << 8) |
                            ((uint32_t)e[14] << 16) | ((uint32_t)e[15] << 24);
    uint64_t part_end = (uint64_t)part_lba + part_sectors;
    if (part_sectors == 0 || part_end > 0x10000000ULL ||
        (dev->sectors != 0 && part_end > (uint64_t)dev->sectors)) {
        return -1;
    }
    if (lba != NULL) {
        *lba = part_lba;
    }
    if (sectors != NULL) {
        *sectors = part_sectors;
    }
    return 0;
}
