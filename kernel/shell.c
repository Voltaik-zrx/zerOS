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

static void cmd_run_user(const char *name)
{
    int pid = proc_spawn_builtin(name);
    if (pid < 0) {
        kprintf("user: cannot start '%s' from /bin (error %d)\n", name, pid);
        return;
    }
    kprintf("user: started %s as pid %d\n", name, pid);
    int status = 0;
    int rc = proc_waitpid(pid, &status);
    if (rc < 0) {
        kprintf("user: waitpid failed (%d)\n", rc);
    } else {
        kprintf("user: pid %d exited with status %d\n", rc, status);
    }
}

static void cmd_help(void)
{
    kprintf("Zerox kernel shell commands:\n");
    kprintf("  help            list commands\n");
    kprintf("  info            kernel, boot and memory summary\n");
    kprintf("  mem             physical allocator and heap statistics\n");
    kprintf("  memtest         run heap allocator self-test\n");
    kprintf("  vmmtest         run dynamic page-table self-test\n");
    kprintf("  disk            list ATA disks and MBR partitions\n");
    kprintf("  disktest        ATA PIO write/read/flush self-test\n");
    kprintf("  init            run /bin/init userland self-test\n");
    kprintf("  sh              run /bin/sh interactive user shell\n");
    kprintf("  run <name>      run /bin/<name> (init, child, sh, cat, ls)\n");
    kprintf("  ps              list processes\n");
    kprintf("  uptime          time since boot (PIT ticks)\n");
    kprintf("  clear           clear VGA text screen\n");
    kprintf("  version         kernel version and build stamp\n");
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
    kprintf("  pipe helpers    cat wc tr grep head\n");
    kprintf("  example         for i in a b c; do echo $i; done | tr a-z A-Z\n");
}

#define VMM_TEST_BASE 0xFFFFE00010000000ULL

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
        stage = 8; /* range map across three pages */
        if (vmm_map_range(base, run, 3, VMM_KERNEL_RW) != VMM_OK) {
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
        for (int i = 0; i < 4; i++) {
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
    kprintf("disktest: PASS (ATA PIO write/read/flush, LBA28 LBA %u)\n", lba);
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
            kprintf("usage: run <name>  (/bin: init, child, sh, cat, ls)\n");
        } else {
            cmd_run_user(argv[1]);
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

static void shell_char(char c)
{
    if (c == 0x03) {
        console_puts("^C\n");
        g_script_len = 0;
        print_prompt();
        return;
    }

    if (c == '\r' || c == '\n') {
        console_putc('\n');
        if (g_script_len >= SCRIPT_MAX - 1) {
            console_puts("zbash: line too long\n");
            g_script_len = 0;
                print_prompt();
            return;
        }
        g_script[g_script_len++] = '\n';
        g_script[g_script_len] = '\0';

        int incomplete = 0;
        int rc = zbash_eval(g_shell, g_script, &incomplete);
        if (rc == ZBASH_INCOMPLETE) {
            print_continuation();
            return;
        }
        g_script_len = 0;
        g_script[0] = '\0';
        print_prompt();
    } else if (c == '\b' || c == 0x7F) {
        if (g_script_len > 0 && g_script[g_script_len - 1] != '\n') {
            g_script_len--;
            g_script[g_script_len] = '\0';
            console_puts("\b \b");
        }
    } else if (c >= 0x20 && c <= 0x7E) {
        if (g_script_len < SCRIPT_MAX - 1) {
            g_script[g_script_len++] = c;
            g_script[g_script_len] = '\0';
            console_putc(c);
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
    g_script_len = 0;
    g_script[0] = '\0';
    print_prompt();

    for (;;) {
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
            __asm__ volatile("hlt" : : : "memory");
        }
    }
}
