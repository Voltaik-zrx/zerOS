#include <zerox/types.h>
#include <zerox/shell.h>
#include <zerox/kprintf.h>
#include <zerox/console.h>
#include <zerox/string.h>
#include <zerox/io.h>
#include <zerox/timer.h>
#include <zerox/pmm.h>
#include <zerox/paging.h>
#include <zerox/vmm.h>
#include <zerox/kheap.h>
#include <zerox/multiboot.h>
#include <zerox/version.h>
#include <zerox/keyboard.h>
#include <zerox/serial.h>
#include <zerox/zbash.h>
#include <zerox/proc.h>
#include <zerox/ata.h>
#include <zerox/vfs.h>

#define SCRIPT_MAX 4096

extern uint8_t _kernel_start[];
extern uint8_t _kernel_end[];
extern uint32_t g_boot_magic;

static void print_prompt(void)
{
    console_set_color(0x0A);
    console_puts("zerox> ");
    console_set_color(0x07);
}

static void print_continuation(void)
{
    console_set_color(0x0B);
    console_puts("> ");
    console_set_color(0x07);
}

static void fill_pattern(uint8_t *p, size_t n, uint8_t value)
{
    for (size_t i = 0; i < n; i++) {
        p[i] = (uint8_t)(value ^ (uint8_t)i);
    }
}

static int check_pattern(const uint8_t *p, size_t n, uint8_t value)
{
    if (p == NULL) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        if (p[i] != (uint8_t)(value ^ (uint8_t)i)) {
            return 0;
        }
    }
    return 1;
}

static void cmd_memtest(void)
{
    struct kheap_stats before = kheap_get_stats();
    struct pmm_stats pmm_before = pmm_get_stats();
    uint64_t page = pmm_alloc_page();
    if (page == 0) {
        kprintf("memtest: FAIL (PMM allocation)\n");
        return;
    }
    pmm_free_page(page);
    pmm_free_page(page); /* duplicate free must not change the free count */
    pmm_free_page(0);    /* page zero is reserved, not an allocation */
    uint64_t kernel_page =
        (uint64_t)(uintptr_t)_kernel_start & ~(PMM_PAGE_SIZE - 1);
    pmm_free_page(kernel_page);
    struct pmm_stats pmm_after = pmm_get_stats();
    if (pmm_after.free_pages != pmm_before.free_pages) {
        kprintf("memtest: FAIL (PMM free accepted reserved or duplicate page)\n");
        return;
    }
    uint8_t *a = kmalloc(32);
    uint8_t *b = kmalloc(4096);
    uint8_t *c = kmalloc(100);
    uint8_t *d = NULL;
    int ok = 1;

    if (a == NULL || b == NULL || c == NULL) {
        ok = 0;
    } else {
        fill_pattern(a, 32, 0xA5);
        fill_pattern(b, 4096, 0x5A);
        fill_pattern(c, 100, 0x3C);
        if (!check_pattern(a, 32, 0xA5) ||
            !check_pattern(b, 4096, 0x5A) ||
            !check_pattern(c, 100, 0x3C)) {
            ok = 0;
        }
        kfree(b);
        b = NULL;
        d = kmalloc(2000);
        if (d == NULL) {
            ok = 0;
        } else {
            fill_pattern(d, 2000, 0xC3);
            if (!check_pattern(a, 32, 0xA5) ||
                !check_pattern(c, 100, 0x3C) ||
                !check_pattern(d, 2000, 0xC3)) {
                ok = 0;
            }
        }
    }

    kfree(d);
    kfree(c);
    kfree(a);
    kfree(b);

    struct kheap_stats after = kheap_get_stats();
    if (ok && (after.used_bytes != before.used_bytes ||
               after.free_bytes != before.free_bytes ||
               after.total_blocks != before.total_blocks)) {
        ok = 0;
    }

    if (ok) {
        /* Large allocation must grow the virtual heap through the VMM. */
        struct kheap_stats mid = kheap_get_stats();
        uint8_t *big = kmalloc(512 * 1024);
        if (big == NULL) {
            ok = 0;
        } else {
            fill_pattern(big, 512 * 1024, 0xD7);
            if (!check_pattern(big, 512 * 1024, 0xD7)) {
                ok = 0;
            }
            kfree(big);
        }
        if (ok) {
            struct kheap_stats grown = kheap_get_stats();
            if (grown.size < mid.size ||
                grown.used_bytes != mid.used_bytes ||
                grown.free_bytes < mid.free_bytes) {
                ok = 0;
            }
        }
        if (!ok) {
            after = kheap_get_stats();
        }
    }

    if (ok) {
        kprintf("memtest: PASS (alloc, split, reuse, free, coalesce, grow)\n");
    } else {
        kprintf("memtest: FAIL (used %lu -> %lu, free %lu -> %lu, blocks %lu -> %lu)\n",
                before.used_bytes, after.used_bytes,
                before.free_bytes, after.free_bytes,
                (uint64_t)before.total_blocks, (uint64_t)after.total_blocks);
    }
}

static void cmd_run_user_argv(const char *name, int argc, char **argv)
{
    int pid;
    if (argc > 1) {
        const char *args[ZEROS_ARG_MAX];
        if (argc > ZEROS_ARG_MAX) {
            kprintf("user: too many arguments\n");
            return;
        }
        for (int i = 0; i < argc; i++) {
            args[i] = argv[i];
        }
        pid = proc_spawn_builtin_argv(name, args, argc);
    } else {
        pid = proc_spawn_builtin(name);
    }
    if (pid < 0) {
        kprintf("user: cannot start '%s' from /bin (error %d)\n", name, pid);
        return;
    }
    kprintf("user: started %s as pid %d\n", name, pid);
    int status = 0;
    int rc = proc_waitpid(pid, &status, 0);
    if (rc < 0) {
        kprintf("user: waitpid failed (%d)\n", rc);
    } else {
        kprintf("user: pid %d exited with status %d\n", rc, status);
    }
}

static void cmd_run_user(const char *name)
{
    cmd_run_user_argv(name, 0, NULL);
}

static void cmd_help(void)
{
    kprintf("Zerox kernel shell commands:\n");
    kprintf("  help            list commands\n");
    kprintf("  info            kernel, boot and memory summary\n");
    kprintf("  mem             physical allocator and heap statistics\n");
    kprintf("  memtest         run heap allocator self-test\n");
    kprintf("  vmmtest         run dynamic page-table self-test\n");
    kprintf("  zerofstest      test atomic Zerofs mount rollback\n");
    kprintf("  proctest        test process timing boundaries\n");
    kprintf("  disk            list ATA disks and MBR partitions\n");
    kprintf("  disktest        ATA PIO write/read/flush self-test\n");
    kprintf("  init            run /bin/init userland self-test\n");
    kprintf("  sh              run /bin/sh interactive user shell\n");
    kprintf("  run <name>      run /bin/<name> (init, child, sh, cat, ls, mount)\n");
    kprintf("  ps              list processes\n");
    kprintf("  uptime          time since boot (PIT ticks)\n");
    kprintf("  clear           clear VGA text screen\n");
    kprintf("  version         kernel version and build stamp\n");
    kprintf("  zfech           compact system summary with ASCII logo\n");
    kprintf("  reboot          reboot the machine\n");
    kprintf("  halt            stop the CPU\n");
    kprintf("\n");
    kprintf("zbash (Bash-compatible scripting shell):\n");
    kprintf("  variables       x=42, $x, ${x:-default}, ${#x}\n");
    kprintf("  expansions      $((1+2*3)), $(command), $?, $#, $@\n");
    kprintf("  control flow    if/elif/else/fi, for, while, until\n");
    kprintf("  functions       name() { ...; }, $1..$9, local, return\n");
    kprintf("  lists/pipes     ; && || | !, groups { ...; }, subshells (...)\n");
    kprintf("  redirection     > >> < ; RAM files are temporary shell storage\n");
    kprintf("  builtins        echo printf test [ set unset export read shift\n");
    kprintf("                  exit return break continue local eval source .\n");
    kprintf("                  cd pwd\n");
    kprintf("  utilities       cat tee ls wc tr grep head tail sort uniq\n");
    kprintf("  line editing    arrows, Home/End, Delete, Ctrl+A/E/U/K/W/L,\n");
    kprintf("                  history Ctrl+P/N or Up/Down, Tab completion\n");
    kprintf("  example         for i in a b c; do echo $i; done | tr a-z A-Z\n");
}

#define VMM_TEST_BASE 0xFFFFE00010000000ULL

static void test_put_le32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void cmd_proctest(void)
{
    uint32_t max = proc_sleep_ms_to_ticks(0xFFFFFFFFu);
    if (proc_sleep_ms_to_ticks(0) != 0 ||
        proc_sleep_ms_to_ticks(1) != 1 ||
        proc_sleep_ms_to_ticks(1000) != TIMER_HZ ||
        max != 429496730u) {
        kprintf("proctest: FAIL (sleep duration conversion)\n");
        return;
    }
    kprintf("proctest: PASS (sleep conversion widened and bounded)\n");
}

static void cmd_zerofstest(void)
{
    static const char mountpoint[] = "/__zerofs_txn_test";
    uint8_t image[16 + 12 + 4 + 1 + 12 + 4];
    memset(image, 0, sizeof(image));
    memcpy(image, "ZEROFS1\0", 8);
    test_put_le32(image + 8, 1);
    test_put_le32(image + 12, 2);

    size_t off = 16;
    test_put_le32(image + off, ZDT_FILE);
    test_put_le32(image + off + 4, 4);
    test_put_le32(image + off + 8, 1);
    off += 12;
    memcpy(image + off, "/one", 4);
    off += 4;
    image[off++] = 'x';

    /* A valid first file followed by a truncated second entry must roll back
     * both the first file and any mountpoint directory created for the image. */
    test_put_le32(image + off, ZDT_FILE);
    test_put_le32(image + off + 4, 4);
    test_put_le32(image + off + 8, 2);
    off += 12;
    memcpy(image + off, "/two", 4);
    off += 4;

    struct kheap_stats before = kheap_get_stats();
    struct vfs_node *node = NULL;
    int rc = zerofs_mount_image(image, off, mountpoint);
    int lookup_rc = vfs_lookup(vfs_root(), mountpoint, &node);
    struct kheap_stats after = kheap_get_stats();
    if (rc != -ZE_INVAL || lookup_rc != -ZE_NOENT ||
        after.used_bytes != before.used_bytes ||
        after.total_blocks != before.total_blocks) {
        kprintf("zerofstest: FAIL (mount=%d lookup=%d heap=%lu/%lu blocks=%u/%u)\n",
                rc, lookup_rc, before.used_bytes, after.used_bytes,
                before.total_blocks, after.total_blocks);
        return;
    }
    kprintf("zerofstest: PASS (truncated mount rolled back without heap leak)\n");
}

static void cmd_vmmtest(void)
{
    struct pmm_stats pmm_before = pmm_get_stats();
    struct vmm_stats vmm_before = vmm_get_stats();
    uint64_t pa = pmm_alloc_page();
    uint64_t pb = pmm_alloc_page();
    uint64_t run = pmm_alloc_contiguous(3);
    uint64_t huge = 0;
    uint64_t leaf = 0;
    uint64_t as = 0;
    uint64_t as_clone = 0;
    uint64_t got_phys = 0;
    uint64_t got_flags = 0;
    int ok = 1;
    int stage = 0;
    const uint64_t base = VMM_TEST_BASE;

    if (pa == 0 || pb == 0 || run == 0) {
        ok = 0;
        stage = 1;
    }

    if (ok) {
        fill_pattern((uint8_t *)(uintptr_t)pa, VMM_PAGE_SIZE, 0x20);
        fill_pattern((uint8_t *)(uintptr_t)pb, VMM_PAGE_SIZE, 0x30);
        for (uint32_t i = 0; i < 3; i++) {
            fill_pattern((uint8_t *)(uintptr_t)(run + (uint64_t)i * VMM_PAGE_SIZE),
                         VMM_PAGE_SIZE, (uint8_t)(0x40 + i));
        }

        stage = 2; /* invalid arguments must be rejected */
        if (vmm_map(base + 1, pa, VMM_KERNEL_RW) != VMM_ERR_INVALID ||
            vmm_map(base, pa + 1, VMM_KERNEL_RW) != VMM_ERR_INVALID ||
            vmm_map(0x0000800000000000ULL, pa, VMM_KERNEL_RW) != VMM_ERR_INVALID ||
            vmm_map(base, 0x0010000000000000ULL, VMM_KERNEL_RW) != VMM_ERR_INVALID ||
            vmm_lookup(base, &got_phys, &got_flags) != VMM_ERR_UNMAPPED) {
            ok = 0;
        }
    }

    if (ok) {
        stage = 3; /* map, conflict, lookup, hardware read/write */
        if (vmm_map(base, pa, VMM_KERNEL_RW) != VMM_OK ||
            vmm_map(base, pa, VMM_KERNEL_RW) != VMM_ERR_MAPPED ||
            vmm_lookup(base, &got_phys, &got_flags) != VMM_OK ||
            got_phys != pa || !(got_flags & VMM_PAGE_PRESENT) ||
            !(got_flags & VMM_PAGE_WRITE) || (got_flags & VMM_PAGE_USER) ||
            (got_flags & VMM_PAGE_HUGE) ||
            !check_pattern((const uint8_t *)(uintptr_t)base,
                           VMM_PAGE_SIZE, 0x20)) {
            ok = 0;
        }
    }

    if (ok) {
        stage = 4; /* writes through the virtual alias reach physical memory */
        fill_pattern((uint8_t *)(uintptr_t)base, VMM_PAGE_SIZE, 0x55);
        if (!check_pattern((const uint8_t *)(uintptr_t)pa,
                           VMM_PAGE_SIZE, 0x55)) {
            ok = 0;
        }
    }

    if (ok) {
        stage = 5; /* protect updates PTE permissions */
        if (vmm_protect(base, VMM_KERNEL_RO) != VMM_OK ||
            vmm_lookup(base, &got_phys, &got_flags) != VMM_OK ||
            got_phys != pa || !(got_flags & VMM_PAGE_PRESENT) ||
            (got_flags & VMM_PAGE_WRITE)) {
            ok = 0;
        } else if (vmm_protect(base, VMM_KERNEL_RW | VMM_PAGE_NX) != VMM_OK ||
                   vmm_lookup(base, &got_phys, &got_flags) != VMM_OK ||
                   !(got_flags & VMM_PAGE_WRITE) ||
                   (((got_flags & VMM_PAGE_NX) != 0) !=
                    (paging_nx_enabled() != 0)) ||
                   vmm_protect(base, VMM_KERNEL_RW) != VMM_OK) {
            ok = 0;
        }
    }

    if (ok) {
        stage = 6; /* unmap must invalidate the TLB for immediate remap */
        if (vmm_unmap(base) != VMM_OK ||
            vmm_lookup(base, &got_phys, &got_flags) != VMM_ERR_UNMAPPED ||
            vmm_unmap(base) != VMM_ERR_UNMAPPED ||
            vmm_map(base, pb, VMM_KERNEL_RW) != VMM_OK ||
            !check_pattern((const uint8_t *)(uintptr_t)base,
                           VMM_PAGE_SIZE, 0x30) ||
            vmm_unmap(base) != VMM_OK) {
            ok = 0;
        }
    }

    if (ok) {
        stage = 7; /* range rollback when a later page is already mapped */
        if (vmm_map(base + VMM_PAGE_SIZE, pb, VMM_KERNEL_RW) != VMM_OK ||
            vmm_map_range(base, run, 3, VMM_KERNEL_RW) != VMM_ERR_MAPPED ||
            vmm_lookup(base, &got_phys, &got_flags) != VMM_ERR_UNMAPPED ||
            vmm_lookup(base + VMM_PAGE_SIZE, &got_phys, &got_flags) != VMM_OK ||
            got_phys != pb ||
            vmm_unmap(base + VMM_PAGE_SIZE) != VMM_OK) {
            ok = 0;
        }
    }

    if (ok) {
        stage = 8; /* reject wrapping and non-canonical ranges before mapping */
        if (vmm_map_range(0xFFFFFFFFFFFFF000ULL, run, 2, VMM_KERNEL_RW) !=
                VMM_ERR_INVALID ||
            vmm_map_range(0x00007FFFFFFFF000ULL, run, 2, VMM_KERNEL_RW) !=
                VMM_ERR_INVALID ||
            vmm_map_range(base, VMM_ADDR_MASK, 2, VMM_KERNEL_RW) !=
                VMM_ERR_INVALID ||
            vmm_lookup(0xFFFFFFFFFFFFF000ULL, NULL, NULL) != VMM_ERR_UNMAPPED ||
            vmm_lookup(0x00007FFFFFFFF000ULL, NULL, NULL) != VMM_ERR_UNMAPPED ||
            vmm_map_range(base, run, 3, VMM_KERNEL_RW) != VMM_OK) {
            ok = 0;
        }
        for (uint32_t i = 0; ok && i < 3; i++) {
            uint64_t v = base + (uint64_t)i * VMM_PAGE_SIZE;
            uint64_t p = run + (uint64_t)i * VMM_PAGE_SIZE;
            if (vmm_lookup(v, &got_phys, &got_flags) != VMM_OK ||
                got_phys != p ||
                !check_pattern((const uint8_t *)(uintptr_t)v,
                               VMM_PAGE_SIZE, (uint8_t)(0x40 + i))) {
                ok = 0;
            }
        }
        if (ok) {
            fill_pattern((uint8_t *)(uintptr_t)(base + VMM_PAGE_SIZE),
                         VMM_PAGE_SIZE, 0x6B);
            if (!check_pattern((const uint8_t *)(uintptr_t)(run + VMM_PAGE_SIZE),
                               VMM_PAGE_SIZE, 0x6B) ||
                vmm_unmap_range(base, 3) != VMM_OK) {
                ok = 0;
            }
        }
        for (uint32_t i = 0; i < 3; i++) {
            if (vmm_lookup(base + (uint64_t)i * VMM_PAGE_SIZE,
                           NULL, NULL) != VMM_ERR_UNMAPPED) {
                ok = 0;
            }
        }
    }

    if (ok) {
        /* Release test physical pages before checking for leaked pages. */
        pmm_free_page(pa);
        pmm_free_page(pb);
        for (uint32_t i = 0; i < 3; i++) {
            pmm_free_page(run + (uint64_t)i * VMM_PAGE_SIZE);
        }
        pa = 0;
        pb = 0;
        run = 0;

        stage = 9; /* all table pages and physical pages must be reclaimed */
        struct pmm_stats pmm_after = pmm_get_stats();
        struct vmm_stats vmm_after = vmm_get_stats();
        if (pmm_after.free_pages != pmm_before.free_pages ||
            vmm_after.table_pages != vmm_before.table_pages ||
            vmm_after.mapped_pages != vmm_before.mapped_pages ||
            vmm_after.pml4_phys != vmm_before.pml4_phys) {
            ok = 0;
        }
    }

    if (ok) {
        struct pmm_stats pmm_before2 = pmm_get_stats();
        struct vmm_stats vmm_before2 = vmm_get_stats();

        stage = 10; /* split a 2 MiB huge page and reclaim everything */
        huge = pmm_alloc_contiguous_aligned(512, 512);
        leaf = pmm_alloc_page();
        if (huge == 0 || leaf == 0) {
            ok = 0;
        }

        if (ok) {
            fill_pattern((uint8_t *)(uintptr_t)(huge + 0x122000ULL),
                         VMM_PAGE_SIZE, 0x71);
            fill_pattern((uint8_t *)(uintptr_t)(huge + 0x123000ULL),
                         VMM_PAGE_SIZE, 0x72);
            fill_pattern((uint8_t *)(uintptr_t)leaf, VMM_PAGE_SIZE, 0x7A);
            if (vmm_map_2m(base, huge, VMM_KERNEL_RW) != VMM_OK ||
                vmm_map_2m(base, huge, VMM_KERNEL_RW) != VMM_ERR_MAPPED ||
                vmm_lookup(base + 0x123000ULL, &got_phys, &got_flags) != VMM_OK ||
                got_phys != huge + 0x123000ULL ||
                !(got_flags & VMM_PAGE_HUGE) ||
                !check_pattern((const uint8_t *)(uintptr_t)(base + 0x123000ULL),
                               VMM_PAGE_SIZE, 0x72) ||
                vmm_unmap(base + 0x123000ULL) != VMM_OK ||
                vmm_lookup(base + 0x123000ULL, NULL, NULL) != VMM_ERR_UNMAPPED ||
                vmm_lookup(base + 0x122000ULL, &got_phys, &got_flags) != VMM_OK ||
                got_phys != huge + 0x122000ULL ||
                (got_flags & VMM_PAGE_HUGE) ||
                !check_pattern((const uint8_t *)(uintptr_t)(base + 0x122000ULL),
                               VMM_PAGE_SIZE, 0x71) ||
                vmm_map(base + 0x123000ULL, leaf, VMM_KERNEL_RW) != VMM_OK ||
                !check_pattern((const uint8_t *)(uintptr_t)(base + 0x123000ULL),
                               VMM_PAGE_SIZE, 0x7A) ||
                vmm_unmap_range(base, 512) != VMM_OK) {
                ok = 0;
            }
        }

        if (ok) {
            for (uint32_t i = 0; i < 512; i++) {
                pmm_free_page(huge + (uint64_t)i * VMM_PAGE_SIZE);
            }
            huge = 0;
            pmm_free_page(leaf);
            leaf = 0;
            struct pmm_stats pmm_after2 = pmm_get_stats();
            struct vmm_stats vmm_after2 = vmm_get_stats();
            if (pmm_after2.free_pages != pmm_before2.free_pages ||
                vmm_after2.table_pages != vmm_before2.table_pages ||
                vmm_after2.mapped_pages != vmm_before2.mapped_pages) {
                ok = 0;
            }
        }
    }

    if (ok) {
        struct pmm_stats pmm_before3 = pmm_get_stats();
        struct vmm_stats vmm_before3 = vmm_get_stats();
        const uint64_t user_va = 0x0000008000000000ULL;

        stage = 11; /* private user address space + switch + destroy */
        pa = pmm_alloc_page();
        if (pa == 0) {
            ok = 0;
        }
        if (ok) {
            fill_pattern((uint8_t *)(uintptr_t)pa, VMM_PAGE_SIZE, 0x91);
            as = vmm_create_as();
            if (as == 0 ||
                vmm_map_as(as, user_va, pa, VMM_USER_RW) != VMM_OK ||
                vmm_lookup(user_va, NULL, NULL) != VMM_ERR_UNMAPPED ||
                vmm_lookup_as(as, user_va, &got_phys, &got_flags) != VMM_OK ||
                got_phys != pa || !(got_flags & VMM_PAGE_USER) ||
                !(got_flags & VMM_PAGE_WRITE) ||
                vmm_switch_as(as) != VMM_OK ||
                vmm_current_pml4() != as ||
                !check_pattern((const uint8_t *)(uintptr_t)user_va,
                               VMM_PAGE_SIZE, 0x91)) {
                ok = 0;
            }
        }
        if (ok) {
            fill_pattern((uint8_t *)(uintptr_t)user_va, VMM_PAGE_SIZE, 0x9C);
            if (vmm_switch_as(vmm_kernel_pml4()) != VMM_OK ||
                !check_pattern((const uint8_t *)(uintptr_t)pa,
                               VMM_PAGE_SIZE, 0x9C) ||
                vmm_lookup(user_va, NULL, NULL) != VMM_ERR_UNMAPPED) {
                ok = 0;
            }
        }
        if (ok) {
            struct pmm_stats pmm_before_clone = pmm_get_stats();
            struct vmm_stats vmm_before_clone = vmm_get_stats();
            uint64_t clone_phys = 0;
            uint64_t clone_flags = 0;
            if (vmm_switch_as(as) != VMM_OK ||
                !check_pattern((const uint8_t *)(uintptr_t)user_va,
                               VMM_PAGE_SIZE, 0x9C)) {
                ok = 0;
            }
            if (ok) {
                as_clone = vmm_clone_as(as);
                if (as_clone == 0 ||
                    vmm_lookup_as(as_clone, user_va, &clone_phys,
                                  &clone_flags) != VMM_OK ||
                    clone_phys == pa ||
                    !(clone_flags & VMM_PAGE_USER) ||
                    !(clone_flags & VMM_PAGE_WRITE) ||
                    !check_pattern((const uint8_t *)(uintptr_t)clone_phys,
                                   VMM_PAGE_SIZE, 0x9C)) {
                    ok = 0;
                }
            }
            if (ok) {
                fill_pattern((uint8_t *)(uintptr_t)clone_phys,
                             VMM_PAGE_SIZE, 0xE3);
                if (!check_pattern((const uint8_t *)(uintptr_t)pa,
                                   VMM_PAGE_SIZE, 0x9C) ||
                    vmm_switch_as(vmm_kernel_pml4()) != VMM_OK) {
                    ok = 0;
                }
            }
            if (ok && as_clone != 0) {
                vmm_destroy_as(as_clone);
                as_clone = 0;
                struct pmm_stats pmm_after_clone = pmm_get_stats();
                struct vmm_stats vmm_after_clone = vmm_get_stats();
                if (pmm_after_clone.free_pages != pmm_before_clone.free_pages ||
                    vmm_after_clone.table_pages != vmm_before_clone.table_pages ||
                    vmm_after_clone.mapped_pages != vmm_before_clone.mapped_pages) {
                    ok = 0;
                }
            }
        }
        if (ok && as != 0) {
            vmm_destroy_as(as);
            as = 0;
            pa = 0; /* the address space owned and freed the page */
            struct pmm_stats pmm_after3 = pmm_get_stats();
            struct vmm_stats vmm_after3 = vmm_get_stats();
            if (pmm_after3.free_pages != pmm_before3.free_pages ||
                vmm_after3.table_pages != vmm_before3.table_pages ||
                vmm_after3.mapped_pages != vmm_before3.mapped_pages ||
                vmm_after3.pml4_phys != vmm_before3.pml4_phys) {
                ok = 0;
            }
        }
    }

    /* Best-effort cleanup after a failed stage. */
    if (as_clone != 0) {
        vmm_destroy_as(as_clone);
        as_clone = 0;
    }
    if (as != 0) {
        (void)vmm_switch_as(vmm_kernel_pml4());
        vmm_destroy_as(as);
        as = 0;
        pa = 0;
    } else if (vmm_current_pml4() != vmm_kernel_pml4()) {
        (void)vmm_switch_as(vmm_kernel_pml4());
    }
    for (uint32_t i = 0; i < 512; i++) {
        (void)vmm_unmap(base + (uint64_t)i * VMM_PAGE_SIZE);
    }
    if (pa != 0) {
        pmm_free_page(pa);
    }
    if (pb != 0) {
        pmm_free_page(pb);
    }
    for (uint32_t i = 0; i < 3; i++) {
        if (run != 0) {
            pmm_free_page(run + (uint64_t)i * VMM_PAGE_SIZE);
        }
    }
    if (huge != 0) {
        for (uint32_t i = 0; i < 512; i++) {
            pmm_free_page(huge + (uint64_t)i * VMM_PAGE_SIZE);
        }
    }
    if (leaf != 0) {
        pmm_free_page(leaf);
    }

    if (ok) {
        kprintf("vmmtest: PASS (4 KiB map/lookup/protect/unmap, TLB flush, "
                "range rollback, 2 MiB split, address space clone, table reclaim)\n");
    } else {
        kprintf("vmmtest: FAIL at stage %d\n", stage);
    }
}

static void cmd_info(void)
{
    struct pmm_stats ps = pmm_get_stats();
    struct kheap_stats hs = kheap_get_stats();
    uint64_t ks = (uint64_t)(uintptr_t)_kernel_start;
    uint64_t ke = (uint64_t)(uintptr_t)_kernel_end;
    uint32_t t = timer_ticks();

    kprintf("ZerOS %s / Zerox %s\n", ZEROS_VERSION, ZEROX_VERSION);
    kprintf("  arch       : x86_64 (64-bit long mode)\n");
    kprintf("  kernel     : 0x%016lx - 0x%016lx (%lu KiB)\n",
            ks, ke, (ke - ks + 1023) >> 10);
    kprintf("  boot magic : 0x%08x %s\n", g_boot_magic,
            g_boot_magic == MULTIBOOT_BOOTLOADER_MAGIC ? "(multiboot ok)" : "(INVALID)");
    kprintf("  memory     : %lu KiB usable, %lu pages free (%lu KiB)\n",
            ps.usable_bytes >> 10, (uint64_t)ps.free_pages,
            ((uint64_t)ps.free_pages * PMM_PAGE_SIZE) >> 10);
    kprintf("  heap       : %lu KiB total, %lu KiB used, %lu KiB free\n",
            hs.size >> 10, hs.used_bytes >> 10, hs.free_bytes >> 10);
    kprintf("  paging     : 4-level x86_64, dynamic 4 KiB VMM, NX=%s\n",
            paging_nx_enabled() ? "on" : "off");
    kprintf("  timer      : %u Hz, %lu ticks, uptime %lu.%02lu s\n",
            (uint32_t)TIMER_HZ, (uint64_t)t, (uint64_t)(t / TIMER_HZ),
            (uint64_t)((t % TIMER_HZ) * 100u / TIMER_HZ));
}

static void cmd_mem(void)
{
    struct pmm_stats ps = pmm_get_stats();
    struct kheap_stats hs = kheap_get_stats();
    struct vmm_stats vs = vmm_get_stats();

    kprintf("PMM : %lu pages total, %lu free, %lu used; %lu KiB usable, %lu KiB tracked\n",
            (uint64_t)ps.total_pages, (uint64_t)ps.free_pages,
            (uint64_t)ps.used_pages, ps.total_bytes >> 10, ps.usable_bytes >> 10);
    kprintf("heap: 0x%016lx..0x%016lx (%lu KiB), used %lu B, free %lu B\n",
            hs.start, hs.start + hs.size, hs.size >> 10,
            hs.used_bytes, hs.free_bytes);
    kprintf("      %lu blocks total, %lu free\n",
            (uint64_t)hs.total_blocks, (uint64_t)hs.free_blocks);
    kprintf("vmm : pml4=0x%016lx, %lu 4 KiB mappings, %lu table pages (%lu KiB)\n",
            vs.pml4_phys, vs.mapped_pages, vs.table_pages,
            vs.table_pages * (VMM_PAGE_SIZE >> 10));
}

static void cmd_version(void)
{
    kprintf("ZerOS %s / Zerox kernel %s (x86_64)\n",
            ZEROS_VERSION, ZEROX_VERSION);
    kprintf("built %s %s\n", __DATE__, __TIME__);
}

static void cmd_zfech(void)
{
    struct pmm_stats ps = pmm_get_stats();
    struct kheap_stats hs = kheap_get_stats();
    uint32_t ticks = timer_ticks();

    console_set_color(0x0A);
    kprintf("    ZZZZZZZ\n");
    kprintf("         ZZ\n");
    kprintf("        ZZ\n");
    kprintf("       ZZ\n");
    kprintf("      ZZ\n");
    kprintf("     ZZ\n");
    kprintf("    ZZZZZZZ\n");
    console_set_color(0x07);

    kprintf("  ZerOS     %s\n", ZEROS_VERSION);
    kprintf("  Kernel    Zerox %s\n", ZEROX_VERSION);
    kprintf("  Arch      x86_64\n");
    kprintf("  Uptime    %lu.%02lu s\n",
            (uint64_t)(ticks / TIMER_HZ),
            (uint64_t)((ticks % TIMER_HZ) * 100u / TIMER_HZ));
    kprintf("  Memory    %lu KiB free\n",
            ((uint64_t)ps.free_pages * PMM_PAGE_SIZE) >> 10);
    kprintf("  Heap      %lu KiB free\n", hs.free_bytes >> 10);
}

static void cmd_disk(void)
{
    int found = 0;
    for (int d = 0; d < ATA_MAX_DRIVES; d++) {
        struct ata_dev *dev = ata_drive(d);
        if (dev == NULL) {
            continue;
        }
        kprintf("ata%d: %s \"%s\", %u sectors\n", d,
                dev->atapi ? "ATAPI (skipped)" : "ATA",
                dev->model, dev->sectors);
        if (dev->atapi) {
            continue;
        }
        found++;
        for (int i = 0; i < ata_partition_count(d); i++) {
            uint32_t lba = 0;
            uint32_t sectors = 0;
            uint8_t type = 0;
            if (ata_get_partition(d, i, &lba, &sectors, &type) != 0) {
                continue;
            }
            kprintf("  part%d: type=0x%02x start=%u sectors=%u\n",
                    i + 1, type, lba, sectors);
        }
    }
    if (!found) {
        kprintf("disk: no ATA disk present\n");
    }
    struct vfs_node *node = NULL;
    if (vfs_lookup(vfs_root(), "/disk", &node) == 0 &&
        node->type == ZDT_DIR && node->children != NULL) {
        kprintf("disk: Zerofs partition mounted at /disk\n");
    } else {
        kprintf("disk: /disk not mounted\n");
    }
}

static void cmd_disktest(void)
{
    struct ata_dev *dev = ata_drive(0);
    if (dev == NULL || dev->atapi) {
        kprintf("disktest: no ATA disk on ata0\n");
        return;
    }
    if (dev->sectors == 0) {
        kprintf("disktest: disk reports no sectors\n");
        return;
    }

    /* Use the very last sector: outside the mounted Zerofs partition. */
    uint32_t lba = dev->sectors - 1;
    static uint8_t wr[512];
    static uint8_t rd[512];
    for (size_t i = 0; i < sizeof(wr); i++) {
        wr[i] = (uint8_t)(0xC3 ^ (uint8_t)i);
    }
    if (ata_write_sectors(0, lba, 1, wr) != 0) {
        kprintf("disktest: FAIL (write LBA %u)\n", lba);
        return;
    }
    if (ata_read_sectors(0, lba, 1, rd) != 0) {
        kprintf("disktest: FAIL (read LBA %u)\n", lba);
        return;
    }
    for (size_t i = 0; i < sizeof(wr); i++) {
        if (rd[i] != wr[i]) {
            kprintf("disktest: FAIL (verify LBA %u, offset %lu)\n",
                    lba, (uint64_t)i);
            return;
        }
    }
    kprintf("disktest: PASS (ATA %s write/read/flush, LBA28 LBA %u)\n",
            ata_dma_available() ? "DMA" : "PIO", lba);
}

static void cmd_uptime(void)
{
    uint32_t t = timer_ticks();
    kprintf("uptime: %lu.%02lu s (%lu ticks @ %u Hz)\n",
            (uint64_t)(t / TIMER_HZ),
            (uint64_t)((t % TIMER_HZ) * 100u / TIMER_HZ),
            (uint64_t)t, (uint32_t)TIMER_HZ);
}

static int shell_command_cb(void *user, int argc, char **argv)
{
    (void)user;
    if (argc <= 0) {
        return 0;
    }
    const char *cmd = argv[0];

    if (strcmp(cmd, "help") == 0) {
        cmd_help();
        return 0;
    }
    if (strcmp(cmd, "info") == 0) {
        cmd_info();
        return 0;
    }
    if (strcmp(cmd, "mem") == 0) {
        cmd_mem();
        return 0;
    }
    if (strcmp(cmd, "memtest") == 0) {
        cmd_memtest();
        return 0;
    }
    if (strcmp(cmd, "vmmtest") == 0) {
        cmd_vmmtest();
        return 0;
    }
    if (strcmp(cmd, "zerofstest") == 0) {
        cmd_zerofstest();
        return 0;
    }
    if (strcmp(cmd, "proctest") == 0) {
        cmd_proctest();
        return 0;
    }
    if (strcmp(cmd, "disk") == 0) {
        cmd_disk();
        return 0;
    }
    if (strcmp(cmd, "disktest") == 0) {
        cmd_disktest();
        return 0;
    }
    if (strcmp(cmd, "init") == 0) {
        cmd_run_user("init");
        return 0;
    }
    if (strcmp(cmd, "sh") == 0) {
        cmd_run_user("sh");
        return 0;
    }
    if (strcmp(cmd, "run") == 0) {
        if (argc < 2) {
            kprintf("usage: run <name> [args...]  (/bin programs)\n");
        } else {
            cmd_run_user_argv(argv[1], argc - 1, argv + 1);
        }
        return 0;
    }
    if (strcmp(cmd, "ps") == 0) {
        proc_list();
        return 0;
    }
    if (strcmp(cmd, "uptime") == 0) {
        cmd_uptime();
        return 0;
    }
    if (strcmp(cmd, "clear") == 0) {
        console_clear();
        return 0;
    }
    if (strcmp(cmd, "version") == 0) {
        cmd_version();
        return 0;
    }
    if (strcmp(cmd, "zfech") == 0) {
        cmd_zfech();
        return 0;
    }
    if (strcmp(cmd, "reboot") == 0) {
        kprintf("rebooting...\n");
        outb(0x64, 0xFE);
        for (;;) {
            cli();
            hlt();
        }
    }
    if (strcmp(cmd, "halt") == 0) {
        kprintf("halting CPU; press Ctrl+C or close QEMU\n");
        cli();
        for (;;) {
            hlt();
        }
    }
    return ZBASH_CMD_NOT_FOUND;
}

static struct zbash *g_shell;
static char g_script[SCRIPT_MAX];
static size_t g_script_len;
static size_t g_cursor;
static int g_prompt_cont;
static int g_esc_state;
static char g_esc_params[16];
static size_t g_esc_param_len;

#define HIST_MAX 16
#define HIST_LINE 192
static char g_history[HIST_MAX][HIST_LINE];
static int g_hist_count;
static int g_hist_pos;
static char g_hist_draft[SCRIPT_MAX];
static size_t g_hist_draft_len;

static size_t line_start_pos(void)
{
    size_t i = g_script_len;
    while (i > 0) {
        if (g_script[i - 1] == '\n') {
            return i;
        }
        i--;
    }
    return 0;
}

/* Redraw the editable current line, given the pre-edit length and cursor. */
static void redraw_line(size_t line_start, size_t old_len, size_t old_cursor)
{
    size_t old_cur_off = old_cursor - line_start;
    for (size_t i = 0; i < old_cur_off; i++) {
        console_putc('\b');
    }
    size_t new_len = g_script_len - line_start;
    size_t old_line_len = old_len - line_start;
    for (size_t i = 0; i < new_len; i++) {
        console_putc(g_script[line_start + i]);
    }
    for (size_t i = new_len; i < old_line_len; i++) {
        console_putc(' ');
    }
    size_t end_col = new_len > old_line_len ? new_len : old_line_len;
    size_t back = end_col - (g_cursor - line_start);
    for (size_t i = 0; i < back; i++) {
        console_putc('\b');
    }
}

static void insert_char(char c)
{
    if (g_script_len >= SCRIPT_MAX - 1) {
        return;
    }
    if (g_cursor == g_script_len) {
        /* Fast path: appending echoes exactly like a plain terminal. */
        g_script[g_script_len++] = c;
        g_script[g_script_len] = '\0';
        g_cursor++;
        console_putc(c);
        return;
    }
    size_t ls = line_start_pos();
    size_t old_len = g_script_len;
    size_t old_cursor = g_cursor;
    memmove(g_script + g_cursor + 1, g_script + g_cursor,
            g_script_len - g_cursor + 1);
    g_script[g_cursor] = c;
    g_script_len++;
    g_cursor++;
    redraw_line(ls, old_len, old_cursor);
}

static void delete_before_cursor(void)
{
    size_t ls = line_start_pos();
    if (g_cursor <= ls) {
        return;
    }
    if (g_cursor == g_script_len) {
        g_script_len--;
        g_script[g_script_len] = '\0';
        g_cursor--;
        console_puts("\b \b");
        return;
    }
    size_t old_len = g_script_len;
    size_t old_cursor = g_cursor;
    memmove(g_script + g_cursor - 1, g_script + g_cursor,
            g_script_len - g_cursor + 1);
    g_script_len--;
    g_cursor--;
    redraw_line(ls, old_len, old_cursor);
}

static void delete_at_cursor(void)
{
    if (g_cursor >= g_script_len) {
        return;
    }
    size_t ls = line_start_pos();
    size_t old_len = g_script_len;
    size_t old_cursor = g_cursor;
    memmove(g_script + g_cursor, g_script + g_cursor + 1,
            g_script_len - g_cursor);
    g_script_len--;
    redraw_line(ls, old_len, old_cursor);
}

static void cursor_left(void)
{
    if (g_cursor > line_start_pos()) {
        g_cursor--;
        console_putc('\b');
    }
}

static void cursor_right(void)
{
    if (g_cursor < g_script_len) {
        console_putc(g_script[g_cursor]);
        g_cursor++;
    }
}

static void cursor_home(void)
{
    size_t ls = line_start_pos();
    while (g_cursor > ls) {
        g_cursor--;
        console_putc('\b');
    }
}

static void cursor_end(void)
{
    while (g_cursor < g_script_len) {
        console_putc(g_script[g_cursor]);
        g_cursor++;
    }
}

static int cursor_is_space(char c)
{
    return c == ' ' || c == '\t';
}

static void cursor_word_left(void)
{
    size_t ls = line_start_pos();
    size_t p = g_cursor;
    while (p > ls && cursor_is_space(g_script[p - 1])) {
        p--;
    }
    while (p > ls && !cursor_is_space(g_script[p - 1])) {
        p--;
    }
    while (g_cursor > p) {
        g_cursor--;
        console_putc('\b');
    }
}

static void cursor_word_right(void)
{
    size_t p = g_cursor;
    while (p < g_script_len && cursor_is_space(g_script[p])) {
        p++;
    }
    while (p < g_script_len && !cursor_is_space(g_script[p])) {
        p++;
    }
    while (g_cursor < p) {
        console_putc(g_script[g_cursor]);
        g_cursor++;
    }
}

static void replace_current_line(const char *text, size_t n)
{
    if (n > SCRIPT_MAX - 1) {
        n = SCRIPT_MAX - 1;
    }
    size_t old_len = g_script_len;
    size_t old_cursor = g_cursor;
    memcpy(g_script, text, n);
    g_script[n] = '\0';
    g_script_len = n;
    g_cursor = n;
    redraw_line(0, old_len, old_cursor);
}

static void history_load(int idx)
{
    replace_current_line(g_history[idx], strlen(g_history[idx]));
}

static void history_up(void)
{
    if (g_hist_count <= 0 || line_start_pos() != 0) {
        return;
    }
    if (g_hist_pos == g_hist_count) {
        if (g_script_len > sizeof(g_hist_draft) - 1) {
            return;
        }
        memcpy(g_hist_draft, g_script, g_script_len);
        g_hist_draft_len = g_script_len;
        g_hist_pos = g_hist_count - 1;
        history_load(g_hist_pos);
        return;
    }
    if (g_hist_pos > 0) {
        g_hist_pos--;
        history_load(g_hist_pos);
    }
}

static void history_down(void)
{
    if (g_hist_pos >= g_hist_count || line_start_pos() != 0) {
        return;
    }
    g_hist_pos++;
    if (g_hist_pos == g_hist_count) {
        replace_current_line(g_hist_draft, g_hist_draft_len);
    } else {
        history_load(g_hist_pos);
    }
}

static void history_push_command(const char *cmd, size_t len)
{
    if (len == 0 || len >= HIST_LINE) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        if (cmd[i] == '\n') {
            return; /* only single-line commands are kept in history */
        }
    }
    if (g_hist_count > 0) {
        const char *last = g_history[g_hist_count - 1];
        if (strlen(last) == len && strncmp(last, cmd, len) == 0) {
            return;
        }
    }
    int slot;
    if (g_hist_count < HIST_MAX) {
        slot = g_hist_count++;
    } else {
        memmove(g_history[0], g_history[1],
                (size_t)(HIST_MAX - 1) * HIST_LINE);
        slot = HIST_MAX - 1;
    }
    memcpy(g_history[slot], cmd, len);
    g_history[slot][len] = '\0';
}

static void ctrl_u_kill(void)
{
    size_t ls = line_start_pos();
    if (g_cursor <= ls) {
        return;
    }
    size_t old_len = g_script_len;
    size_t old_cursor = g_cursor;
    memmove(g_script + ls, g_script + g_cursor, g_script_len - g_cursor + 1);
    g_script_len -= g_cursor - ls;
    g_cursor = ls;
    redraw_line(ls, old_len, old_cursor);
}

static void ctrl_k_kill(void)
{
    if (g_cursor >= g_script_len) {
        return;
    }
    size_t ls = line_start_pos();
    size_t old_len = g_script_len;
    size_t old_cursor = g_cursor;
    g_script_len = g_cursor;
    g_script[g_cursor] = '\0';
    redraw_line(ls, old_len, old_cursor);
}

static void ctrl_w_kill(void)
{
    size_t ls = line_start_pos();
    size_t p = g_cursor;
    while (p > ls && g_script[p - 1] == ' ') {
        p--;
    }
    while (p > ls && g_script[p - 1] != ' ') {
        p--;
    }
    if (p >= g_cursor) {
        return;
    }
    size_t old_len = g_script_len;
    size_t old_cursor = g_cursor;
    memmove(g_script + p, g_script + g_cursor, g_script_len - g_cursor + 1);
    g_script_len -= g_cursor - p;
    g_cursor = p;
    redraw_line(ls, old_len, old_cursor);
}

static void clear_screen_redraw(void)
{
    console_clear();
    if (g_prompt_cont) {
        print_continuation();
    } else {
        print_prompt();
    }
    size_t ls = line_start_pos();
    for (size_t i = ls; i < g_script_len; i++) {
        console_putc(g_script[i]);
    }
    size_t back = g_script_len - g_cursor;
    for (size_t i = 0; i < back; i++) {
        console_putc('\b');
    }
}

static void reset_prompt_state(void)
{
    g_script_len = 0;
    g_script[0] = '\0';
    g_cursor = 0;
    g_prompt_cont = 0;
    g_hist_pos = g_hist_count;
    g_esc_state = 0;
    g_esc_param_len = 0;
    g_esc_params[0] = '\0';
    print_prompt();
}

static void submit_line(void)
{
    /* Show any characters hidden to the right of the cursor, then newline. */
    for (size_t i = g_cursor; i < g_script_len; i++) {
        console_putc(g_script[i]);
    }
    console_putc('\n');
    g_esc_state = 0;

    if (g_script_len >= SCRIPT_MAX - 1) {
        console_puts("zbash: line too long\n");
        reset_prompt_state();
        return;
    }
    g_script[g_script_len++] = '\n';
    g_script[g_script_len] = '\0';
    g_cursor = g_script_len;

    int incomplete = 0;
    int rc = zbash_eval(g_shell, g_script, &incomplete);
    if (rc == ZBASH_INCOMPLETE) {
        g_prompt_cont = 1;
        g_hist_pos = g_hist_count;
        print_continuation();
        g_cursor = g_script_len;
        return;
    }
    history_push_command(g_script, g_script_len - 1);
    g_script_len = 0;
    g_script[0] = '\0';
    g_cursor = 0;
    g_prompt_cont = 0;
    g_hist_pos = g_hist_count;
    print_prompt();
}

/* ------------------------------------------------------------------ */
/* tab completion                                                     */
/* ------------------------------------------------------------------ */

static const char *const g_completion_commands[] = {
    ":", "true", "false", "echo", "printf", "test", "[", "set", "unset",
    "export", "read", "shift", "exit", "return", "break", "continue",
    "local", "eval", "source", ".", "cd", "pwd", "mkdir", "rmdir", "rm",
    "touch", "cp", "mv", "cat", "ls", "wc", "tr", "grep", "head", "tail", "sort", "uniq",
    "help", "info", "mem",
    "memtest", "vmmtest", "zerofstest", "proctest", "disk", "disktest", "init", "sh", "run", "ps",
    "uptime", "clear", "version", "zfech", "reboot", "halt", NULL
};

static int at_command_position(size_t ws)
{
    size_t i = ws;
    while (i > 0 && (g_script[i - 1] == ' ' || g_script[i - 1] == '\t')) {
        i--;
    }
    if (i == 0) {
        return 1;
    }
    char c = g_script[i - 1];
    return c == '|' || c == '&' || c == ';' || c == '(' || c == '\n';
}

static void redraw_prompt_line(void)
{
    if (g_prompt_cont) {
        print_continuation();
    } else {
        print_prompt();
    }
    size_t ls = line_start_pos();
    for (size_t i = ls; i < g_script_len; i++) {
        console_putc(g_script[i]);
    }
    for (size_t i = g_cursor; i < g_script_len; i++) {
        console_putc('\b');
    }
}

static void replace_word_at_cursor(size_t ws, const char *repl, int add_space)
{
    size_t rlen = strlen(repl);
    size_t ins = rlen + (add_space ? 1 : 0);
    size_t suffix = g_script_len - g_cursor;
    size_t new_len = ws + ins + suffix;
    if (new_len >= SCRIPT_MAX) {
        return;
    }
    size_t ls = line_start_pos();
    size_t old_len = g_script_len;
    size_t old_cursor = g_cursor;
    memmove(g_script + ws + ins, g_script + g_cursor, suffix);
    memcpy(g_script + ws, repl, rlen);
    if (add_space) {
        g_script[ws + rlen] = ' ';
    }
    g_script_len = new_len;
    g_script[new_len] = '\0';
    g_cursor = ws + ins;
    redraw_line(ls, old_len, old_cursor);
}

static void tab_complete(void)
{
    size_t ws = g_cursor;
    while (ws > 0) {
        char c = g_script[ws - 1];
        if (c == ' ' || c == '\t' || c == '|' || c == '&' || c == ';' ||
            c == '<' || c == '>' || c == '(' || c == ')' || c == '\n') {
            break;
        }
        ws--;
    }
    size_t wlen = g_cursor - ws;
    if (wlen >= ZEROS_PATH_MAX - 1) {
        return;
    }
    char word[ZEROS_PATH_MAX];
    memcpy(word, g_script + ws, wlen);
    word[wlen] = '\0';

    int cmd_pos = at_command_position(ws);
    if (cmd_pos && strchr(word, '/') == NULL) {
        const char *first = NULL;
        int count = 0;
        size_t lcp = 0;
        for (int k = 0; g_completion_commands[k] != NULL; k++) {
            const char *cmd = g_completion_commands[k];
            if (strncmp(cmd, word, wlen) != 0) {
                continue;
            }
            size_t cl = strlen(cmd);
            if (count == 0) {
                first = cmd;
                lcp = cl;
            } else {
                size_t j = 0;
                while (j < lcp && cmd[j] == first[j]) {
                    j++;
                }
                lcp = j;
            }
            count++;
        }
        if (count == 1) {
            replace_word_at_cursor(ws, first, 1);
            return;
        }
        if (count > 1) {
            if (lcp > wlen) {
                char prefix[ZEROS_PATH_MAX];
                memcpy(prefix, first, lcp);
                prefix[lcp] = '\0';
                replace_word_at_cursor(ws, prefix, 0);
            } else {
                for (int k = 0; g_completion_commands[k] != NULL; k++) {
                    const char *cmd = g_completion_commands[k];
                    if (strncmp(cmd, word, wlen) == 0) {
                        console_puts(cmd);
                        console_putc('\n');
                    }
                }
                redraw_prompt_line();
            }
            return;
        }
    }

    char out[ZEROS_PATH_MAX];
    int isdir = 0;
    int rc = zbash_complete_path(g_shell, word, out, sizeof(out), &isdir);
    if (rc == 1) {
        replace_word_at_cursor(ws, out, !isdir);
    } else if (rc == 3) {
        replace_word_at_cursor(ws, out, 0);
    } else if (rc == 2) {
        redraw_prompt_line();
    }
}

static int esc_has_ctrl(void)
{
    /*
     * CSI parameter strings are `n;m...` where an xterm modifier is
     * 1 + bitmask: Ctrl adds 4, so 5 (Shift+Ctrl=6, Alt+Ctrl=7 also count).
     */
    const char *p = g_esc_params;
    int field = 0;
    while (*p != '\0') {
        int num = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            num = num * 10 + (*p - '0');
            p++;
            digits++;
        }
        if (field > 0 && digits > 0 && (num & 4) != 0) {
            return 1;
        }
        field++;
        if (*p == ';') {
            p++;
        } else {
            break;
        }
    }
    return 0;
}

static int esc_first_param(void)
{
    int num = 0;
    const char *p = g_esc_params;
    while (*p >= '0' && *p <= '9') {
        num = num * 10 + (*p - '0');
        p++;
    }
    return num;
}

static void handle_csi_final(char final, int ctrl)
{
    switch (final) {
    case 'A': history_up(); break;
    case 'B': history_down(); break;
    case 'C':
        if (ctrl) {
            cursor_word_right();
        } else {
            cursor_right();
        }
        break;
    case 'D':
        if (ctrl) {
            cursor_word_left();
        } else {
            cursor_left();
        }
        break;
    case 'H': cursor_home(); break;
    case 'F': cursor_end(); break;
    case '~': {
        int n = esc_first_param();
        if (n == 3) {
            delete_at_cursor();
        } else if (n == 1 || n == 7) {
            cursor_home();
        } else if (n == 4 || n == 8) {
            cursor_end();
        }
        break;
    }
    default: break;
    }
}

static void handle_escape(char c)
{
    if (g_esc_state == 1) {
        if (c == '[' || c == 'O') {
            g_esc_state = 2;
            g_esc_param_len = 0;
            g_esc_params[0] = '\0';
        } else {
            g_esc_state = 0;
        }
        return;
    }
    if (g_esc_state == 2) {
        if ((c >= '0' && c <= '9') || c == ';') {
            if (g_esc_param_len + 1 < sizeof(g_esc_params)) {
                g_esc_params[g_esc_param_len++] = c;
                g_esc_params[g_esc_param_len] = '\0';
            }
            return;
        }
        g_esc_state = 0;
        int ctrl = esc_has_ctrl();
        handle_csi_final(c, ctrl);
        g_esc_param_len = 0;
        g_esc_params[0] = '\0';
    }
}

static void shell_char(char c)
{
    if (g_esc_state != 0) {
        handle_escape(c);
        return;
    }
    if (c == 0x1B) {
        g_esc_state = 1;
        return;
    }
    if (c == 0x03) { /* Ctrl+C */
        console_puts("^C\n");
        reset_prompt_state();
        return;
    }
    if (c == '\r' || c == '\n') {
        submit_line();
        return;
    }
    if (c == '\b' || c == 0x7F) {
        delete_before_cursor();
        return;
    }
    switch ((unsigned char)c) {
    case 0x0C: /* Ctrl+L */
        clear_screen_redraw();
        return;
    case 0x01: /* Ctrl+A */
        cursor_home();
        return;
    case 0x05: /* Ctrl+E */
        cursor_end();
        return;
    case 0x02: /* Ctrl+B */
        cursor_left();
        return;
    case 0x06: /* Ctrl+F */
        cursor_right();
        return;
    case 0x15: /* Ctrl+U */
        ctrl_u_kill();
        return;
    case 0x0B: /* Ctrl+K */
        ctrl_k_kill();
        return;
    case 0x17: /* Ctrl+W */
        ctrl_w_kill();
        return;
    case 0x10: /* Ctrl+P */
        history_up();
        return;
    case 0x0E: /* Ctrl+N */
        history_down();
        return;
    case 0x09: /* Tab */
        tab_complete();
        return;
    case 0x04: /* Ctrl+D: delete under cursor; ignore on an empty line */
        if (g_cursor < g_script_len) {
            delete_at_cursor();
        }
        return;
    default:
        break;
    }
    if (c >= 0x20 && c <= 0x7E) {
        insert_char(c);
    }
}

static int shell_read_line(void *user, char *buf, size_t cap)
{
    (void)user;
    if (buf == NULL || cap == 0) {
        return -1;
    }
    size_t len = 0;
    int esc = 0;
    for (;;) {
        if (proc_console_user_claimed()) {
            proc_yield();
            __asm__ volatile("hlt" : : : "memory");
            continue;
        }
        int c = keyboard_getchar();
        if (c < 0) {
            c = serial_getchar();
        }
        if (c < 0) {
            proc_yield();
            __asm__ volatile("hlt" : : : "memory");
            continue;
        }
        if (esc != 0) {
            if (esc == 1) {
                esc = (c == '[' || c == 'O') ? 2 : 0;
            } else if (esc == 2) {
                esc = (c == '3') ? 3 : 0;
            } else {
                esc = 0;
            }
            continue;
        }
        if (c == 0x1B) {
            esc = 1;
            continue;
        }
        if (c == 0x03) {
            console_puts("^C\n");
            return -1;
        }
        if (c == '\r' || c == '\n') {
            console_putc('\n');
            buf[len] = '\0';
            return (int)len;
        }
        if (c == '\b' || c == 0x7F) {
            if (len > 0) {
                len--;
                console_puts("\b \b");
            }
            continue;
        }
        if (c == 0x04 && len == 0) {
            return -1;
        }
        if (c >= 0x20 && c <= 0x7E) {
            if (len + 1 < cap) {
                buf[len++] = (char)c;
                console_putc((char)c);
            }
        }
    }
}

void shell_run(void)
{
    g_shell = zbash_create();
    if (g_shell == NULL) {
        kprintf("shell: failed to create zbash\n");
        for (;;) {
            cli();
            hlt();
        }
    }
    zbash_set_command_cb(g_shell, shell_command_cb, NULL);
    zbash_set_input_cb(g_shell, shell_read_line, NULL);
    g_script_len = 0;
    g_script[0] = '\0';
    g_cursor = 0;
    g_prompt_cont = 0;
    g_esc_state = 0;
    g_hist_count = 0;
    g_hist_pos = 0;
    print_prompt();

    for (;;) {
        if (proc_console_user_claimed()) {
            proc_yield();
            __asm__ volatile("hlt" : : : "memory");
            continue;
        }
        int c;
        int got = 0;

        while ((c = keyboard_getchar()) >= 0) {
            shell_char((char)c);
            got = 1;
        }
        while ((c = serial_getchar()) >= 0) {
            shell_char((char)c);
            got = 1;
        }
        if (!got) {
            proc_yield();
            __asm__ volatile("hlt" : : : "memory");
        }
    }
}
