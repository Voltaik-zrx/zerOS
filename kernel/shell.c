#include <zerox/types.h>
#include <zerox/shell.h>
#include <zerox/kprintf.h>
#include <zerox/console.h>
#include <zerox/string.h>
#include <zerox/io.h>
#include <zerox/timer.h>
#include <zerox/pmm.h>
#include <zerox/kheap.h>
#include <zerox/multiboot.h>
#include <zerox/version.h>
#include <zerox/keyboard.h>
#include <zerox/serial.h>

#define LINE_MAX 128

extern uint8_t _kernel_start[];
extern uint8_t _kernel_end[];
extern uint32_t g_boot_magic;

static void print_prompt(void)
{
    console_set_color(0x0A);
    console_puts("zerox> ");
    console_set_color(0x07);
}

static void trim_trailing(char *s)
{
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = '\0';
    }
}

static int split_command(char *line, char **cmd, char **args)
{
    while (*line == ' ' || *line == '\t') {
        line++;
    }
    if (*line == '\0') {
        return 0;
    }
    *cmd = line;
    while (*line != '\0' && *line != ' ' && *line != '\t') {
        line++;
    }
    if (*line != '\0') {
        *line++ = '\0';
        while (*line == ' ' || *line == '\t') {
            line++;
        }
    }
    *args = line;
    return 1;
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
        kprintf("memtest: PASS (alloc, split, reuse, free, coalesce)\n");
    } else {
        kprintf("memtest: FAIL (used %lu -> %lu, free %lu -> %lu, blocks %lu -> %lu)\n",
                before.used_bytes, after.used_bytes,
                before.free_bytes, after.free_bytes,
                (uint64_t)before.total_blocks, (uint64_t)after.total_blocks);
    }
}

static void cmd_help(void)
{
    kprintf("Zerox kernel shell commands:\n");
    kprintf("  help            list commands\n");
    kprintf("  info            kernel, boot and memory summary\n");
    kprintf("  mem             physical allocator and heap statistics\n");
    kprintf("  memtest         run heap allocator self-test\n");
    kprintf("  uptime          time since boot (PIT ticks)\n");
    kprintf("  echo <text>     print text\n");
    kprintf("  clear           clear VGA text screen\n");
    kprintf("  version         kernel version and build stamp\n");
    kprintf("  reboot          reboot the machine\n");
    kprintf("  halt            stop the CPU\n");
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
    kprintf("  timer      : %u Hz, %lu ticks, uptime %lu.%02lu s\n",
            (uint32_t)TIMER_HZ, (uint64_t)t, (uint64_t)(t / TIMER_HZ),
            (uint64_t)((t % TIMER_HZ) * 100u / TIMER_HZ));
}

static void cmd_mem(void)
{
    struct pmm_stats ps = pmm_get_stats();
    struct kheap_stats hs = kheap_get_stats();

    kprintf("PMM : %lu pages total, %lu free, %lu used; %lu KiB usable, %lu KiB tracked\n",
            (uint64_t)ps.total_pages, (uint64_t)ps.free_pages,
            (uint64_t)ps.used_pages, ps.total_bytes >> 10, ps.usable_bytes >> 10);
    kprintf("heap: 0x%016lx..0x%016lx (%lu KiB), used %lu B, free %lu B\n",
            hs.start, hs.start + hs.size, hs.size >> 10,
            hs.used_bytes, hs.free_bytes);
    kprintf("      %lu blocks total, %lu free\n",
            (uint64_t)hs.total_blocks, (uint64_t)hs.free_blocks);
}

static void cmd_version(void)
{
    kprintf("ZerOS %s / Zerox kernel %s (x86_64)\n",
            ZEROS_VERSION, ZEROX_VERSION);
    kprintf("built %s %s\n", __DATE__, __TIME__);
}

static void cmd_uptime(void)
{
    uint32_t t = timer_ticks();
    kprintf("uptime: %lu.%02lu s (%lu ticks @ %u Hz)\n",
            (uint64_t)(t / TIMER_HZ),
            (uint64_t)((t % TIMER_HZ) * 100u / TIMER_HZ),
            (uint64_t)t, (uint32_t)TIMER_HZ);
}

static void shell_exec(char *line)
{
    char *cmd;
    char *args;

    trim_trailing(line);
    if (!split_command(line, &cmd, &args)) {
        return;
    }

    if (strcmp(cmd, "help") == 0) {
        cmd_help();
    } else if (strcmp(cmd, "info") == 0) {
        cmd_info();
    } else if (strcmp(cmd, "mem") == 0) {
        cmd_mem();
    } else if (strcmp(cmd, "memtest") == 0) {
        cmd_memtest();
    } else if (strcmp(cmd, "uptime") == 0) {
        cmd_uptime();
    } else if (strcmp(cmd, "echo") == 0) {
        kprintf("%s\n", args);
    } else if (strcmp(cmd, "clear") == 0) {
        console_clear();
    } else if (strcmp(cmd, "version") == 0) {
        cmd_version();
    } else if (strcmp(cmd, "reboot") == 0) {
        kprintf("rebooting...\n");
        outb(0x64, 0xFE);
        for (;;) {
            cli();
            hlt();
        }
    } else if (strcmp(cmd, "halt") == 0) {
        kprintf("halting CPU; press Ctrl+C or close QEMU\n");
        cli();
        for (;;) {
            hlt();
        }
    } else {
        kprintf("unknown command: %s (try 'help')\n", cmd);
    }
}

static void shell_char(char c)
{
    static char line[LINE_MAX];
    static size_t len;

    if (c == '\r' || c == '\n') {
        console_putc('\n');
        line[len] = '\0';
        if (len > 0) {
            shell_exec(line);
        }
        len = 0;
        print_prompt();
    } else if (c == '\b' || c == 0x7F) {
        if (len > 0) {
            len--;
            console_puts("\b \b");
        }
    } else if (c >= 0x20 && c <= 0x7E) {
        if (len < LINE_MAX - 1) {
            line[len++] = c;
            console_putc(c);
        }
    }
}

void shell_run(void)
{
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
