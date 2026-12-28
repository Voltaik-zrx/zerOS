#ifndef ZEROX_ATA_H
#define ZEROX_ATA_H

#include <zerox/types.h>

#define ATA_MAX_DRIVES 2
#define ATA_MAX_PARTITIONS 128

struct ata_dev {
    int present;
    int atapi;
    char model[41];
    uint32_t sectors;       /* LBA28 sector count (0 if unknown) */
};

/* Detect drives on the primary ATA bus (master and slave). */
void ata_init(void);
void ata_irq_enable(void);
int ata_dma_available(void);

/* Detected drive info; NULL if idx out of range or drive absent. */
struct ata_dev *ata_drive(int idx);

/* LBA28 sector access on the primary bus (PCI bus-master DMA when
 * available, PIO fallback). buf must hold count*512 bytes. Return 0 on
 * success, -1 on error/timeout. */
int ata_read_sectors(int drive, uint32_t lba, uint8_t count, void *buf);
int ata_write_sectors(int drive, uint32_t lba, uint8_t count, const void *buf);

/* MBR partition table of the given drive.
 * idx 0..3; returns 0 and fills the outputs for a non-empty entry. */
int ata_get_partition(int drive, int idx, uint32_t *lba, uint32_t *sectors,
                      uint8_t *type);
int ata_partition_count(int drive);

#endif
