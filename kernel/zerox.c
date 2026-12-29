#include <zerox/types.h>
#include <zerox/console.h>
#include <zerox/kprintf.h>
#include <zerox/multiboot.h>
#include <zerox/gdt.h>
#include <zerox/idt.h>
#include <zerox/pic.h>
#include <zerox/timer.h>
#include <zerox/keyboard.h>
#include <zerox/pmm.h>
#include <zerox/paging.h>
#include <zerox/vmm.h>
#include <zerox/kheap.h>
#include <zerox/shell.h>
#include <zerox/proc.h>
#include <zerox/vfs.h>
#include <zerox/ata.h>
#include <zerox/block.h>
#include <zerox/version.h>
#include <zerox/io.h>

extern const unsigned char zeros_initramfs[];
extern const unsigned long zeros_initramfs_len;

uint32_t g_boot_magic;
struct multiboot_info *g_mbi;

void kernel_main(uint32_t magic, struct multiboot_info *mbi)
{
    console_init();
    g_boot_magic = magic;
    g_mbi = mbi;

    kprintf("\n");
    kprintf("============================================================\n");
    kprintf("  ZerOS / Zerox kernel %s  (x86_64, 64-bit long mode)\n", ZEROX_VERSION);
    kprintf("  built %s %s\n", __DATE__, __TIME__);
    kprintf("============================================================\n");

    if (magic != MULTIBOOT_BOOTLOADER_MAGIC) {
        kpanic("bad multiboot magic 0x%08x (expected 0x%08x)",
               magic, MULTIBOOT_BOOTLOADER_MAGIC);
    }
    if (mbi == NULL) {
        kpanic("multiboot info pointer is NULL");
    }

    if (mbi->flags & MULTIBOOT_INFO_BOOT_LOADER_NAME) {
        kprintf("[boot] loader: %s\n",
                (const char *)(uintptr_t)mbi->boot_loader_name);
    }
    const char *cmdline = "";
    if (mbi->flags & MULTIBOOT_INFO_CMDLINE) {
        cmdline = (const char *)(uintptr_t)mbi->cmdline;
        kprintf("[boot] cmdline: %s\n", cmdline);
    }
    vfs_set_cmdline(cmdline);

    gdt_init();
    kprintf("[cpu] GDT + 64-bit TSS loaded (kernel/user segments, ring-0 stack, #DF IST)\n");

    idt_init();
    kprintf("[cpu] IDT loaded (32 exception + 16 IRQ gates)\n");

    pmm_init(magic, mbi);
    struct pmm_stats ps = pmm_get_stats();
    kprintf("[mem] PMM: %lu KiB usable detected, %lu pages tracked (%lu KiB), "
            "%lu free (%lu KiB)\n",
            ps.total_bytes >> 10, (uint64_t)ps.total_pages,
            ps.usable_bytes >> 10, (uint64_t)ps.free_pages,
            ((uint64_t)ps.free_pages * PMM_PAGE_SIZE) >> 10);

    paging_init();
    vmm_init();
    kheap_init();
    zerofs_init(zeros_initramfs, zeros_initramfs_len);
    ata_init();
    block_init();
    if (zerofs_mount_first_partition("/disk") != 0) {
        kprintf("[vfs] no Zerofs disk partition found; /disk not mounted\n");
    }
    devfs_init();
    procfs_init();
    ramfs_init();
    kprintf("[vfs] /proc uptime, memory and partition information ready\n");
    kprintf("[vfs] /dev/null, /dev/zero and /dev/ram0 devices ready\n");
    proc_init();
    kprintf("[proc] scheduler ready: task 0 is the kernel shell (pid 0), ring-3 user tasks supported\n");

    pic_init();
    ata_irq_enable();
    timer_init(TIMER_HZ);
    keyboard_init();
    kprintf("[irq] 8259 PIC remapped (0x20/0x28), PIT %u Hz, PS/2 keyboard\n",
            (uint32_t)TIMER_HZ);

    sti();
    kprintf("[boot] interrupts enabled; starting systemz-init and kernel shell\n");
    int init_rc = proc_start_init("/bin/systemz-init");
    if (init_rc < 0) {
        kprintf("[boot] systemz-init unavailable (%d); continuing with kernel shell\n",
                init_rc);
    } else {
        /* Let PID 1 begin its boot pass before the kernel shell prompt so
         * mount/boot diagnostics stay ahead of interactive input. */
        proc_yield();
    }
    kprintf("\n");
    shell_run();
}
