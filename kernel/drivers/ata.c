/*
 * ATA driver: primary bus, LBA28, PCI bus-master DMA with PIO fallback.
 *
 * DMA uses one-sector bounce buffers and IRQ14/15 completion. Early boot and
 * machines without a PCI bus-master IDE controller use bounded PIO polling.
 * LBA28 addresses up to 128 GiB. ATAPI is detected and skipped.
 */

#include <zerox/ata.h>
#include <zerox/io.h>
#include <zerox/string.h>
#include <zerox/kprintf.h>
#include <zerox/kheap.h>
#include <zerox/idt.h>
#include <zerox/pic.h>
#include <zerox/pmm.h>
#include <zerox/vmm.h>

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
#define ATA_CMD_READ_DMA       0xC8
#define ATA_CMD_WRITE_DMA      0xCA
#define PCI_CONFIG_ADDR        0xCF8
#define PCI_CONFIG_DATA        0xCFC
#define PCI_COMMAND            0x04
#define PCI_COMMAND_IO          0x0001
#define PCI_BAR4               0x20
#define PCI_CLASS_REV          0x08
#define PCI_BUSMASTER_ENABLE   0x0004
#define ATA_DMA_SECTOR_BYTES   512u
#define ATA_DMA_BM_CMD         0x00
#define ATA_DMA_BM_STATUS      0x02
#define ATA_DMA_BM_PRDT        0x04
#define ATA_DMA_START          0x01
#define ATA_DMA_DIR_WRITE      0x08
#define ATA_DMA_ACTIVE         0x01
#define ATA_DMA_ERROR          0x02
#define ATA_DMA_IRQ            0x04
#define ATA_PRD_EOT            0x8000

/* Bounded spin: generous for real hardware, instant under QEMU. */
#define ATA_SPIN_LIMIT 20000000u

static struct ata_dev drives[ATA_MAX_DRIVES];
static uint16_t busmaster_base;
static uint8_t busmaster_dev;
static uint8_t busmaster_fn;
static uint64_t dma_buffer_phys;
static uint64_t dma_prdt_phys;
static volatile uint32_t dma_irq_seen;
static volatile uint32_t dma_irq_status;
static volatile uint32_t dma_in_flight;
static int dma_enabled;

#define RFLAGS_IF (1ULL << 9)

struct ata_prd { uint32_t address; uint16_t count; uint16_t flags; } __attribute__((packed));

static uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t reg)
{
    uint32_t address = 0x80000000u | ((uint32_t)bus << 16) |
        ((uint32_t)dev << 11) | ((uint32_t)fn << 8) | (reg & 0xFCu);
    outl(PCI_CONFIG_ADDR, address);
    return inl(PCI_CONFIG_DATA);
}

static void pci_write16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t reg,
                        uint16_t value)
{
    uint32_t address = 0x80000000u | ((uint32_t)bus << 16) |
        ((uint32_t)dev << 11) | ((uint32_t)fn << 8) | (reg & 0xFCu);
    outl(PCI_CONFIG_ADDR, address);
    outw((uint16_t)(PCI_CONFIG_DATA + (reg & 2u)), value);
}

static void ata_dma_irq(struct regs *regs)
{
    UNUSED(regs);
    if (busmaster_base == 0) {
        return;
    }
    uint8_t status = inb(busmaster_base + ATA_DMA_BM_STATUS);
    if (!(status & (ATA_DMA_IRQ | ATA_DMA_ERROR))) {
        return;
    }
    outb(busmaster_base + ATA_DMA_BM_STATUS, ATA_DMA_ERROR | ATA_DMA_IRQ);
    (void)inb(ATA_IO_STATUS);
    if (dma_in_flight) {
        dma_irq_status = status;
        __asm__ volatile("" ::: "memory");
        dma_irq_seen = 1;
    }
}

static void ata_find_busmaster(void)
{
    for (uint8_t dev = 0; dev < 32; dev++) {
        for (uint8_t fn = 0; fn < 8; fn++) {
            uint32_t id = pci_read32(0, dev, fn, 0);
            if ((id & 0xFFFFu) == 0xFFFFu) continue;
            uint32_t class_reg = pci_read32(0, dev, fn, PCI_CLASS_REV);
            uint8_t prog_if = (uint8_t)(class_reg >> 8);
            if (((class_reg >> 24) & 0xFFu) != 0x01 ||
                ((class_reg >> 16) & 0xFFu) != 0x01 ||
                (prog_if & 0x80u) == 0 || (prog_if & 0x01u) != 0) {
                continue;       /* need primary-channel legacy mode + BM */
            }
            uint32_t bar4 = pci_read32(0, dev, fn, PCI_BAR4);
            if ((bar4 & 0x3u) != 1u || (bar4 & 0xFFFF0000u) != 0 ||
                (bar4 & 0xFFFCu) == 0) continue;
            uint16_t base = (uint16_t)(bar4 & 0xFFFCu);
            uint64_t buffer = pmm_alloc_contiguous(1);
            uint64_t prdt = pmm_alloc_contiguous(1);
            if (!buffer || !prdt) {
                if (buffer) pmm_free_page(buffer);
                if (prdt) pmm_free_page(prdt);
                return;
            }
            memset((void *)(uintptr_t)buffer, 0, PMM_PAGE_SIZE);
            memset((void *)(uintptr_t)prdt, 0, PMM_PAGE_SIZE);
            struct ata_prd *entry = (struct ata_prd *)(uintptr_t)prdt;
            entry->address = (uint32_t)buffer;
            entry->count = ATA_DMA_SECTOR_BYTES;
            entry->flags = ATA_PRD_EOT;
            uint32_t command = pci_read32(0, dev, fn, PCI_COMMAND);
            pci_write16(0, dev, fn, PCI_COMMAND,
                        (uint16_t)((command & 0xFFFFu) | PCI_COMMAND_IO |
                                   PCI_BUSMASTER_ENABLE));
            dma_buffer_phys = buffer;
            dma_prdt_phys = prdt;
            busmaster_base = base;
            busmaster_dev = dev;
            busmaster_fn = fn;
            kprintf("[ata] PCI IDE bus-master DMA at I/O 0x%x (IRQ14)\n",
                    (uint32_t)busmaster_base);
            return;
        }
    }
}

struct ata_partition_record {
    uint32_t lba;
    uint32_t sectors;
    uint8_t type;
    uint8_t valid;
};

struct ata_partition_cache {
    int loaded;
    int gpt;
    int count;
    struct ata_partition_record entries[ATA_MAX_PARTITIONS];
};

static struct ata_partition_cache partition_cache[ATA_MAX_DRIVES];

static uint32_t ata_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t ata_le64(const uint8_t *p)
{
    return (uint64_t)ata_le32(p) | ((uint64_t)ata_le32(p + 4) << 32);
}

static uint32_t ata_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static int guid_is_zero(const uint8_t *guid)
{
    uint8_t value = 0;
    for (int i = 0; i < 16; i++) {
        value |= guid[i];
    }
    return value == 0;
}

static int parse_gpt(int drive, struct ata_dev *dev,
                     struct ata_partition_cache *cache)
{
    uint8_t header[512];
    if (ata_read_sectors(drive, 1, 1, header) != 0 ||
        memcmp(header, "EFI PART", 8) != 0) {
        return -1;
    }
    uint32_t header_size = ata_le32(header + 12);
    uint32_t header_crc = ata_le32(header + 16);
    uint64_t current_lba = ata_le64(header + 24);
    uint64_t first_usable = ata_le64(header + 40);
    uint64_t last_usable = ata_le64(header + 48);
    uint64_t entries_lba = ata_le64(header + 72);
    uint32_t entry_count = ata_le32(header + 80);
    uint32_t entry_size = ata_le32(header + 84);
    uint32_t entries_crc = ata_le32(header + 88);
    if (header_size < 92 || header_size > sizeof(header) || current_lba != 1 ||
        entry_count == 0 || entry_count > ATA_MAX_PARTITIONS ||
        entry_size < 128 || entry_size > 512 || (entry_size & 7u) != 0 ||
        first_usable > last_usable ||
        (dev->sectors != 0 && last_usable >= dev->sectors)) {
        return -1;
    }
    uint8_t header_copy[512];
    memcpy(header_copy, header, header_size);
    memset(header_copy + 16, 0, sizeof(uint32_t));
    if (ata_crc32(header_copy, header_size) != header_crc) {
        return -1;
    }
    uint64_t table_bytes = (uint64_t)entry_count * entry_size;
    uint64_t table_sectors = (table_bytes + 511u) / 512u;
    uint64_t table_end = entries_lba + table_sectors;
    if (entries_lba < 2 || table_end < entries_lba || table_end > 0x10000000ULL ||
        (dev->sectors != 0 && table_end > dev->sectors) ||
        table_bytes > 65536u) {
        return -1;
    }
    uint8_t *table = kmalloc((size_t)(table_sectors * 512u));
    if (table == NULL) {
        return -1;
    }
    uint64_t done = 0;
    int read_ok = 1;
    while (done < table_sectors) {
        uint64_t left = table_sectors - done;
        uint8_t count = left > 32 ? 32 : (uint8_t)left;
        if (ata_read_sectors(drive, (uint32_t)(entries_lba + done), count,
                             table + done * 512u) != 0) {
            read_ok = 0;
            break;
        }
        done += count;
    }
    if (!read_ok || ata_crc32(table, (size_t)table_bytes) != entries_crc) {
        kfree(table);
        return -1;
    }
    memset(cache->entries, 0, sizeof(cache->entries));
    for (uint32_t i = 0; i < entry_count; i++) {
        const uint8_t *entry = table + (size_t)i * entry_size;
        if (guid_is_zero(entry)) {
            continue;
        }
        uint64_t first = ata_le64(entry + 32);
        uint64_t last = ata_le64(entry + 40);
        if (first < first_usable || last < first || last > last_usable ||
            first > 0x0FFFFFFFu || last >= 0x10000000ULL ||
            (dev->sectors != 0 && last >= dev->sectors) ||
            last - first + 1 > 0xFFFFFFFFULL) {
            kfree(table);
            return -1;
        }
        cache->entries[i].lba = (uint32_t)first;
        cache->entries[i].sectors = (uint32_t)(last - first + 1);
        cache->entries[i].type = 0x83;
        cache->entries[i].valid = 1;
    }
    cache->count = (int)entry_count;
    cache->gpt = 1;
    kfree(table);
    return 0;
}

static void load_partitions(int drive)
{
    struct ata_partition_cache *cache = &partition_cache[drive];
    if (cache->loaded) {
        return;
    }
    cache->loaded = 1;
    cache->count = 0;
    struct ata_dev *dev = ata_drive(drive);
    uint8_t mbr[512];
    if (dev == NULL || dev->atapi || ata_read_sectors(drive, 0, 1, mbr) != 0 ||
        mbr[510] != 0x55 || mbr[511] != 0xAA) {
        return;
    }
    int protective = 0;
    for (int i = 0; i < 4; i++) {
        if (mbr[0x1BE + i * 16 + 4] == 0xEE) {
            protective = 1;
            break;
        }
    }
    if (protective) {
        (void)parse_gpt(drive, dev, cache);
        return;
    }
    cache->count = 4;
    for (int i = 0; i < 4; i++) {
        const uint8_t *entry = mbr + 0x1BE + (size_t)i * 16;
        uint32_t start = ata_le32(entry + 8);
        uint32_t sectors = ata_le32(entry + 12);
        uint64_t end = (uint64_t)start + sectors;
        if (entry[4] == 0 || sectors == 0 || end > 0x10000000ULL ||
            (dev->sectors != 0 && end > dev->sectors)) {
            continue;
        }
        cache->entries[i].lba = start;
        cache->entries[i].sectors = sectors;
        cache->entries[i].type = entry[4];
        cache->entries[i].valid = 1;
    }
}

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
    ata_find_busmaster();
    if (busmaster_base != 0) {
        irq_register(14, ata_dma_irq);
    }
}

void ata_irq_enable(void)
{
    if (busmaster_base == 0 || dma_buffer_phys == 0 || dma_prdt_phys == 0) return;
    outb(ATA_ALT_STATUS, 0); /* clear nIEN after the PIC has been remapped */
    pic_unmask(14);
    dma_enabled = 1;
}

int ata_dma_available(void)
{
    return dma_enabled;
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

static uint64_t ata_irq_save_cli(void)
{
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static void ata_irq_restore(uint64_t flags)
{
    if (flags & RFLAGS_IF) {
        __asm__ volatile("sti" ::: "memory");
    } else {
        __asm__ volatile("cli" ::: "memory");
    }
}

static void ata_soft_reset(void)
{
    outb(ATA_ALT_STATUS, 0x06); /* SRST + nIEN */
    for (int i = 0; i < 20; i++) io_wait();
    outb(ATA_ALT_STATUS, 0x02); /* clear SRST, keep nIEN */
    for (int i = 0; i < 20; i++) io_wait();
    uint32_t spins = ATA_SPIN_LIMIT;
    while (spins-- > 0) {
        uint8_t st = ata_status();
        if (st == 0xFF || !(st & ATA_ST_BSY)) {
            return;
        }
    }
}

static int ata_dma_transfer(uint8_t drive, uint32_t sector, uint8_t command,
                            uint8_t direction)
{
    uint64_t flags = ata_irq_save_cli();
    if (ata_wait_idle() != 0) {
        ata_irq_restore(flags);
        return -1;
    }
    outb(ATA_IO_DRIVE, 0xE0 | (uint8_t)(drive << 4) |
        (uint8_t)((sector >> 24) & 0x0F));
    outb(ATA_IO_COUNT, 1);
    outb(ATA_IO_LBA_LO, (uint8_t)sector);
    outb(ATA_IO_LBA_MID, (uint8_t)(sector >> 8));
    outb(ATA_IO_LBA_HI, (uint8_t)(sector >> 16));
    outl(busmaster_base + ATA_DMA_BM_PRDT, (uint32_t)dma_prdt_phys);
    outb(busmaster_base + ATA_DMA_BM_CMD, direction);
    outb(busmaster_base + ATA_DMA_BM_STATUS, ATA_DMA_ERROR | ATA_DMA_IRQ);
    dma_irq_seen = 0;
    dma_irq_status = 0;
    dma_in_flight = 1;
    __asm__ volatile("" ::: "memory");
    outb(ATA_IO_COMMAND, command);
    outb(busmaster_base + ATA_DMA_BM_CMD, direction);
    outb(busmaster_base + ATA_DMA_BM_CMD, (uint8_t)(direction | ATA_DMA_START));

    /* Syscalls run with IF clear (interrupt gate); let IRQ14 through while
     * waiting, then restore the caller's interrupt flag. */
    __asm__ volatile("sti" ::: "memory");
    uint32_t spins = ATA_SPIN_LIMIT;
    while (!dma_irq_seen && spins-- > 0) {
        __asm__ volatile("pause" ::: "memory");
    }
    __asm__ volatile("cli" ::: "memory");
    uint8_t bm_status = inb(busmaster_base + ATA_DMA_BM_STATUS);
    uint32_t irq_status = dma_irq_status;
    uint32_t seen = dma_irq_seen;
    dma_in_flight = 0;
    outb(busmaster_base + ATA_DMA_BM_CMD, direction);

    int ok = seen && (irq_status & ATA_DMA_IRQ) &&
             !(irq_status & ATA_DMA_ERROR) &&
             !(bm_status & (ATA_DMA_ACTIVE | ATA_DMA_ERROR));
    if (ok && ata_wait_idle() != 0) {
        ok = 0;
    }
    ata_irq_restore(flags);
    return ok ? 0 : -1;
}

static void ata_dma_fallback(const char *op, uint32_t sector)
{
    dma_enabled = 0;
    if (busmaster_base != 0) {
        outb(busmaster_base + ATA_DMA_BM_CMD, 0);
        outb(busmaster_base + ATA_DMA_BM_STATUS, ATA_DMA_ERROR | ATA_DMA_IRQ);
        uint32_t command = pci_read32(0, busmaster_dev, busmaster_fn,
                                      PCI_COMMAND);
        pci_write16(0, busmaster_dev, busmaster_fn, PCI_COMMAND,
                    (uint16_t)((command & 0xFFFFu) &
                               ~PCI_BUSMASTER_ENABLE));
    }
    pic_mask(14);
    ata_soft_reset();
    kprintf("[ata] DMA %s failed at LBA %u; using PIO\n", op, sector);
}

static int ata_dma_read(int drive, uint32_t lba, uint8_t count, void *buf)
{
    uint8_t *out = (uint8_t *)buf;
    for (uint16_t s = 0; s < count; s++) {
        if (ata_dma_transfer((uint8_t)drive, lba + s, ATA_CMD_READ_DMA, 0) != 0) {
            return -1;
        }
        memcpy(out + (size_t)s * ATA_DMA_SECTOR_BYTES,
               (const void *)(uintptr_t)dma_buffer_phys, ATA_DMA_SECTOR_BYTES);
    }
    return 0;
}

static int ata_dma_write(int drive, uint32_t lba, uint8_t count,
                         const void *buf)
{
    const uint8_t *in = (const uint8_t *)buf;
    for (uint16_t s = 0; s < count; s++) {
        memcpy((void *)(uintptr_t)dma_buffer_phys,
               in + (size_t)s * ATA_DMA_SECTOR_BYTES, ATA_DMA_SECTOR_BYTES);
        __asm__ volatile("" ::: "memory");
        if (ata_dma_transfer((uint8_t)drive, lba + s, ATA_CMD_WRITE_DMA,
                             ATA_DMA_DIR_WRITE) != 0) {
            return -1;
        }
    }
    outb(ATA_IO_COMMAND, ATA_CMD_FLUSH_CACHE);
    ata_400ns();
    return ata_wait_idle();
}

int ata_read_sectors(int drive, uint32_t lba, uint8_t count, void *buf)
{
    struct ata_dev *dev;
    if (buf == NULL || ata_rw_check(drive, lba, count, &dev) != 0) {
        return -1;
    }
    if (dma_enabled) {
        if (ata_dma_read(drive, lba, count, buf) == 0) {
            return 0;
        }
        ata_dma_fallback("read", lba);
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
    if (dma_enabled) {
        if (ata_dma_write(drive, lba, count, buf) == 0) {
            return 0;
        }
        ata_dma_fallback("write", lba);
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
    struct ata_dev *dev = ata_drive(drive);
    if (dev == NULL || dev->atapi || idx < 0 || idx >= ATA_MAX_PARTITIONS) {
        return -1;
    }
    load_partitions(drive);
    struct ata_partition_cache *cache = &partition_cache[drive];
    if (idx >= cache->count || !cache->entries[idx].valid) {
        return -1;
    }
    if (type != NULL) {
        *type = cache->entries[idx].type;
    }
    if (lba != NULL) {
        *lba = cache->entries[idx].lba;
    }
    if (sectors != NULL) {
        *sectors = cache->entries[idx].sectors;
    }
    return 0;
}

int ata_partition_count(int drive)
{
    struct ata_dev *dev = ata_drive(drive);
    if (dev == NULL || dev->atapi) {
        return 0;
    }
    load_partitions(drive);
    return partition_cache[drive].count;
}
