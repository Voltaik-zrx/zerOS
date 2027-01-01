#include <zeros/unistd.h>

static volatile int handled_signal;

static void record_signal(int sig)
{
    handled_signal = sig;
}

static void fail(const char *msg)
{
    puts("init: FAIL ");
    puts(msg);
    puts("\n");
    _exit(1);
}

int main(void)
{
    puts("init: hello from ring 3, pid=");
    put_int(getpid());
    puts(" ppid=");
    put_int(getppid());
    puts("\n");
    if (getpid() <= 0) {
        fail("getpid");
    }
    if (tcgetpgrp(0) != getpgid(0)) {
        fail("controlling terminal foreground group");
    }

    long bad = write(1, (const void *)0x1000, 4);
    if (bad != -ZE_FAULT) {
        fail("user pointer check");
    }
    puts("init: user pointer check ok\n");

    long b0 = brk(0);
    long b1 = brk((void *)(b0 + 8192));
    if (b0 <= 0 || b1 < b0 + 8192) {
        fail("brk grow");
    }
    unsigned char *heap = (unsigned char *)b0;
    heap[0] = 0x11;
    heap[4096] = 0x22;
    heap[8191] = 0x33;
    if (heap[0] != 0x11 || heap[4096] != 0x22 || heap[8191] != 0x33) {
        fail("brk memory");
    }
    puts("init: brk ok\n");

    unsigned char *m = (unsigned char *)mmap(0, 8192,
                                             ZPROT_READ | ZPROT_WRITE,
                                             ZMAP_PRIVATE | ZMAP_ANONYMOUS);
    if ((long)m < 0) {
        fail("mmap");
    }
    m[0] = 0x5A;
    m[4096] = 0x6B;
    m[8191] = 0xA5;
    if (m[0] != 0x5A || m[4096] != 0x6B || m[8191] != 0xA5) {
        fail("mmap memory");
    }
    if (munmap(m, 8192) < 0) {
        fail("munmap");
    }
    puts("init: mmap ok\n");

    /* VFS / initramfs / file descriptor tests. */
    struct zeros_stat info;
    if (stat("/etc/motd", &info) < 0 || info.type != ZDT_FILE || info.size != 18) {
        fail("stat motd");
    }
    if (stat("/bin", &info) < 0 || info.type != ZDT_DIR) {
        fail("stat /bin");
    }
    if (stat("/no/such", &info) != -ZE_NOENT) {
        fail("stat missing");
    }

    int fd = open("/etc/motd", ZO_RDONLY);
    if (fd < 0) {
        fail("open motd");
    }
    char buf[64];
    long n = read(fd, buf, sizeof(buf) - 1);
    if (n != 18 || memcmp(buf, "Welcome to ZerOS!\n", 18) != 0) {
        fail("read motd");
    }
    if (lseek(fd, 0, ZSEEK_SET) != 0 || read(fd, buf, 1) != 1 || buf[0] != 'W') {
        fail("lseek set");
    }
    if (lseek(fd, 0, ZSEEK_END) != 18) {
        fail("lseek end");
    }
    if (lseek(fd, -2, ZSEEK_END) != 16 || read(fd, buf, 2) != 2 ||
        buf[0] != '!' || buf[1] != '\n') {
        fail("lseek relative");
    }
    if (lseek(fd, -1, ZSEEK_SET) != -ZE_INVAL) {
        fail("lseek negative");
    }
    if (write(fd, "x", 1) != -ZE_BADF) {
        fail("write read-only fd");
    }
    if (close(fd) != 0) {
        fail("close");
    }
    if (close(fd) != -ZE_BADF) {
        fail("close invalid");
    }
    if (open("/no/such", ZO_RDONLY) != -ZE_NOENT) {
        fail("open missing");
    }
    if (open("/etc/motd", ZO_WRONLY) != -ZE_ROFS) {
        fail("open write rofs");
    }
    if (open("/no/such", ZO_RDONLY | ZO_CREAT) != -ZE_NOENT) {
        fail("open create missing parent");
    }

    fd = open("/bin", ZO_RDONLY);
    if (fd < 0) {
        fail("open /bin");
    }
    struct zeros_dirent ents[8];
    int seen_init = 0, seen_child = 0, seen_sh = 0;
    int seen_cat = 0, seen_ls = 0;
    for (;;) {
        long got = getdents(fd, ents, sizeof(ents));
        if (got < 0) {
            fail("getdents");
        }
        if (got == 0) {
            break;
        }
        long count = got / (long)sizeof(ents[0]);
        for (long i = 0; i < count; i++) {
            if (strcmp(ents[i].name, "init") == 0) seen_init = 1;
            if (strcmp(ents[i].name, "child") == 0) seen_child = 1;
            if (strcmp(ents[i].name, "sh") == 0) seen_sh = 1;
            if (strcmp(ents[i].name, "cat") == 0) seen_cat = 1;
            if (strcmp(ents[i].name, "ls") == 0) seen_ls = 1;
        }
    }
    if (!seen_init || !seen_child || !seen_sh || !seen_cat || !seen_ls) {
        fail("getdents /bin contents");
    }
    if (getdents(fd, ents, 8) != -ZE_INVAL) {
        fail("getdents small buffer");
    }
    if (read(fd, buf, 1) != -ZE_ISDIR) {
        fail("read directory");
    }
    close(fd);
    puts("init: vfs read/stat/lseek/getdents ok\n");

    fd = open("/dev/zero", ZO_RDONLY);
    if (fd < 0) {
        fail("open /dev/zero");
    }
    unsigned char zeros[16];
    memset(zeros, 0xA5, sizeof(zeros));
    if (read(fd, zeros, sizeof(zeros)) != (long)sizeof(zeros)) {
        fail("read /dev/zero length");
    }
    for (unsigned long i = 0; i < sizeof(zeros); i++) {
        if (zeros[i] != 0) {
            fail("read /dev/zero contents");
        }
    }
    if (read(fd, zeros, sizeof(zeros)) != (long)sizeof(zeros)) {
        fail("read /dev/zero repeated");
    }
    close(fd);
    puts("init: /dev/zero read ok\n");

    if (stat("/dev/ram0", &info) < 0 || info.type != ZDT_FILE ||
        info.size != 65536) {
        fail("stat /dev/ram0");
    }
    fd = open("/dev/ram0", ZO_RDWR);
    if (fd < 0) {
        fail("open /dev/ram0");
    }
    if (write(fd, "ram0-data", 9) != 9 ||
        lseek(fd, 0, ZSEEK_SET) != 0 || read(fd, buf, 9) != 9 ||
        memcmp(buf, "ram0-data", 9) != 0) {
        fail("read/write /dev/ram0");
    }
    if (lseek(fd, 65532, ZSEEK_SET) != 65532 || write(fd, "tail", 4) != 4) {
        fail("write /dev/ram0 tail");
    }
    if (write(fd, "x", 1) != -ZE_NOSPC) {
        fail("/dev/ram0 capacity bound");
    }
    close(fd);
    fd = open("/dev/ram0", ZO_RDONLY);
    if (fd < 0 || lseek(fd, 65532, ZSEEK_SET) != 65532 ||
        read(fd, buf, 4) != 4 || memcmp(buf, "tail", 4) != 0) {
        fail("reopen /dev/ram0");
    }
    close(fd);
    fd = open("/dev/ram0", ZO_WRONLY | ZO_TRUNC);
    if (fd < 0) {
        fail("truncate /dev/ram0");
    }
    close(fd);
    fd = open("/dev/ram0", ZO_RDONLY);
    if (fd < 0 || read(fd, buf, 9) != 9) {
        fail("read cleared /dev/ram0");
    }
    for (int i = 0; i < 9; i++) {
        if (buf[i] != 0) {
            fail("cleared /dev/ram0 contents");
        }
    }
    close(fd);
    puts("init: /dev/ram0 RAM disk ok\n");

    fd = open("/proc/meminfo", ZO_RDONLY);
    if (fd < 0) {
        fail("open /proc/meminfo");
    }
    n = read(fd, buf, sizeof(buf) - 1);
    if (n <= 0 || memcmp(buf, "MemTotal: ", 10) != 0) {
        fail("read /proc/meminfo");
    }
    close(fd);
    fd = open("/proc/uptime", ZO_RDONLY);
    if (fd < 0 || read(fd, buf, sizeof(buf) - 1) <= 0) {
        fail("read /proc/uptime");
    }
    close(fd);
    fd = open("/proc/partitions", ZO_RDONLY);
    if (fd < 0 || read(fd, buf, sizeof(buf) - 1) <= 0 ||
        memcmp(buf, "major minor", 11) != 0) {
        fail("read /proc/partitions");
    }
    close(fd);
    fd = open("/proc/cmdline", ZO_RDONLY);
    if (fd < 0 || read(fd, buf, sizeof(buf) - 1) <= 0) {
        fail("read /proc/cmdline");
    }
    close(fd);
    puts("init: /proc information nodes ok\n");

    fd = open("/tmp/ramfs-test", ZO_CREAT | ZO_RDWR | ZO_TRUNC);
    if (fd < 0 || write(fd, "ramfs", 5) != 5 || lseek(fd, 0, ZSEEK_SET) != 0 ||
        read(fd, buf, 5) != 5 || memcmp(buf, "ramfs", 5) != 0) {
        fail("writable ramfs create/write/read");
    }
    close(fd);
    fd = open("/tmp/ramfs-test", ZO_WRONLY | ZO_APPEND);
    if (fd < 0 || write(fd, "-append", 7) != 7) {
        fail("writable ramfs append");
    }
    close(fd);
    fd = open("/tmp/ramfs-test", ZO_RDONLY);
    if (fd < 0 || read(fd, buf, 12) != 12 || memcmp(buf, "ramfs-append", 12) != 0) {
        fail("writable ramfs append contents");
    }
    close(fd);
    if (open("/etc/new-file", ZO_CREAT | ZO_WRONLY) != -ZE_ROFS) {
        fail("read-only filesystem create protection");
    }
    fd = open("/tmp/rename-source", ZO_CREAT | ZO_RDWR | ZO_TRUNC);
    int target_fd = open("/tmp/rename-target", ZO_CREAT | ZO_RDWR | ZO_TRUNC);
    if (fd < 0 || target_fd < 0 || write(fd, "source", 6) != 6 ||
        write(target_fd, "target", 6) != 6 || lseek(fd, 0, ZSEEK_SET) != 0 ||
        lseek(target_fd, 0, ZSEEK_SET) != 0) {
        fail("rename setup");
    }
    if (rename("/tmp/rename-source", "/tmp/rename-moved") != 0 ||
        stat("/tmp/rename-source", &info) != -ZE_NOENT) {
        fail("rename success and old name removal");
    }
    int moved_fd = open("/tmp/rename-moved", ZO_RDONLY);
    if (moved_fd < 0 || read(moved_fd, buf, 6) != 6 ||
        memcmp(buf, "source", 6) != 0) {
        fail("rename readback");
    }
    close(moved_fd);
    if (rename("/tmp/rename-moved", "/tmp/rename-target") != 0 ||
        stat("/tmp/rename-moved", &info) != -ZE_NOENT ||
        read(target_fd, buf, 6) != 6 || memcmp(buf, "target", 6) != 0 ||
        read(fd, buf, 6) != 6 || memcmp(buf, "source", 6) != 0) {
        fail("rename overwrite and open fd safety");
    }
    close(fd);
    close(target_fd);
    moved_fd = open("/tmp/rename-target", ZO_RDONLY);
    if (moved_fd < 0 || read(moved_fd, buf, 6) != 6 ||
        memcmp(buf, "source", 6) != 0) {
        fail("rename overwrite readback");
    }
    close(moved_fd);
    if (rename("/tmp/no-rename-source", "/tmp/no-rename-target") != -ZE_NOENT ||
        rename("/tmp", "/tmp/rename-dir") != -ZE_ISDIR ||
        rename("/tmp/rename-target", "/tmp/../etc/renamed") != -ZE_INVAL ||
        rename("/disk/readme.txt", "/disk/renamed.txt") != -ZE_ROFS ||
        rename("/tmp/rename-target", "/etc/renamed") != -ZE_INVAL) {
        fail("rename error cases");
    }
    puts("init: writable ramfs rename and fd safety ok\n");
    puts("init: writable ramfs ok\n");

    char cwd[ZEROS_PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) <= 0 || strcmp(cwd, "/") != 0) {
        fail("getcwd root");
    }
    if (chdir("/etc") != 0 || getcwd(cwd, sizeof(cwd)) <= 0 ||
        strcmp(cwd, "/etc") != 0) {
        fail("chdir /etc");
    }
    fd = open("motd", ZO_RDONLY);
    if (fd < 0) {
        fail("open relative");
    }
    close(fd);
    if (chdir("/") != 0) {
        fail("chdir root");
    }
    if (chdir("/etc/motd") != -ZE_NOTDIR) {
        fail("chdir file");
    }
    puts("init: cwd and relative paths ok\n");

    /* Disk-backed Zerofs mount (optional: skipped when /disk is absent). */
    {
        struct zeros_stat dst;
        if (stat("/disk", &dst) < 0 || dst.type != ZDT_DIR) {
            puts("init: disk fs test skipped (no /disk)\n");
        } else {
            int dfd = open("/disk/readme.txt", ZO_RDONLY);
            if (dfd < 0) {
                fail("open /disk/readme.txt");
            }
            char dbuf[64];
            long dn = read(dfd, dbuf, sizeof(dbuf) - 1);
            if (dn != 20 || memcmp(dbuf, "ZerOS disk fs ready\n", 20) != 0) {
                fail("read /disk/readme.txt");
            }
            close(dfd);
            if (stat("/disk/data/merhaba.txt", &dst) < 0 ||
                dst.type != ZDT_FILE) {
                fail("stat /disk/data/merhaba.txt");
            }
            puts("init: disk fs ok\n");
        }
    }

    if (mount(0, 2, "/disk2") != 0) {
        fail("mount syscall");
    }
    if (mount(0, 2, "/disk2") != -ZE_EXIST ||
        mount(9, 1, "/invalid-drive") != -ZE_INVAL ||
        mount(0, 1, (const char *)0x100000) != -ZE_FAULT) {
        fail("mount validation");
    }
    fd = open("/disk2/readme.txt", ZO_RDONLY);
    if (fd < 0) {
        fail("open syscall-mounted partition");
    }
    {
        char mount_buf[32];
        long mount_len = read(fd, mount_buf, sizeof(mount_buf));
        close(fd);
        if (mount_len != 20 ||
            memcmp(mount_buf, "ZerOS disk fs ready\n", 20) != 0) {
            fail("read syscall-mounted partition");
        }
    }
    puts("init: second MBR partition mount and validation ok\n");
    if (mount(1, 1, "/gptdisk") != 0) {
        fail("mount GPT partition");
    }
    fd = open("/gptdisk/readme.txt", ZO_RDONLY);
    if (fd < 0) {
        fail("open GPT-mounted filesystem");
    }
    {
        char gpt_buf[32];
        long gpt_len = read(fd, gpt_buf, sizeof(gpt_buf));
        close(fd);
        if (gpt_len != 20 ||
            memcmp(gpt_buf, "ZerOS disk fs ready\n", 20) != 0) {
            fail("read GPT-mounted filesystem");
        }
    }
    puts("init: GPT partition and CRC validation ok\n");

    /* PID 1 owns the ZRWFS mount; verify it rejects a second writer. */
    fd = open("/persist/hello.txt", ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
    if (fd < 0 || write(fd, "persist-data", 12) != 12) {
        fail("create/write ZRWFS file");
    }
    close(fd);
    fd = open("/persist/hello.txt", ZO_WRONLY | ZO_APPEND);
    if (fd < 0 || write(fd, "-more", 5) != 5) {
        fail("append ZRWFS file");
    }
    close(fd);
    fd = open("/persist/hello.txt", ZO_RDONLY);
    if (fd < 0 || read(fd, buf, 32) != 17 ||
        memcmp(buf, "persist-data-more", 17) != 0) {
        fail("read ZRWFS file");
    }
    close(fd);
    fd = open("/persist/hello.txt", ZO_WRONLY);
    if (fd < 0 || lseek(fd, 3583, ZSEEK_SET) != 3583 ||
        write(fd, "ab", 2) != -ZE_NOSPC) {
        fail("ZRWFS capacity bound");
    }
    close(fd);
    fd = open("/persist/hello.txt", ZO_RDWR | ZO_TRUNC);
    if (fd < 0 || write(fd, "xyz", 3) != 3) {
        fail("truncate/rewrite ZRWFS file");
    }
    close(fd);
    if (mount(0, 3, "/rwfs2") != -ZE_BUSY) {
        fail("reject duplicate ZRWFS mount");
    }
    fd = open("/persist/hello.txt", ZO_WRONLY | ZO_APPEND);
    if (fd < 0 || write(fd, "!", 1) != 1) {
        fail("write original ZRWFS mount after rejection");
    }
    close(fd);
    fd = open("/persist/hello.txt", ZO_RDONLY);
    if (fd < 0 || read(fd, buf, 8) != 4 || memcmp(buf, "xyz!", 4) != 0) {
        fail("read original ZRWFS mount after rejection");
    }
    close(fd);
    puts("init: writable ZRWFS single-writer guard ok\n");

    /* ZRWFS rename/unlink persistence and open-fd safety. */
    {
        int zfd = open("/persist/rename-src", ZO_CREAT | ZO_RDWR | ZO_TRUNC);
        if (zfd < 0 || write(zfd, "renamed", 7) != 7) {
            fail("ZRWFS rename setup");
        }
        close(zfd);
        if (rename("/persist/rename-src", "/persist/rename-dst") != 0 ||
            stat("/persist/rename-src", &info) != -ZE_NOENT ||
            stat("/persist/rename-dst", &info) != 0) {
            fail("ZRWFS rename");
        }
        zfd = open("/persist/rename-dst", ZO_RDONLY);
        if (zfd < 0 || read(zfd, buf, 7) != 7 || memcmp(buf, "renamed", 7) != 0) {
            fail("ZRWFS rename contents");
        }
        close(zfd);

        int ztarget = open("/persist/overwrite", ZO_CREAT | ZO_RDWR | ZO_TRUNC);
        if (ztarget < 0 || write(ztarget, "olddata", 7) != 7) {
            fail("ZRWFS overwrite setup");
        }
        if (rename("/persist/rename-dst", "/persist/overwrite") != 0 ||
            stat("/persist/rename-dst", &info) != -ZE_NOENT) {
            fail("ZRWFS rename overwrite");
        }
        if (lseek(ztarget, 0, ZSEEK_SET) != 0 ||
            read(ztarget, buf, 7) != 7 || memcmp(buf, "olddata", 7) != 0) {
            fail("ZRWFS overwritten open fd");
        }
        zfd = open("/persist/overwrite", ZO_RDONLY);
        if (zfd < 0 || read(zfd, buf, 7) != 7 ||
            memcmp(buf, "renamed", 7) != 0) {
            fail("ZRWFS overwrite contents");
        }
        close(zfd);

        int zunlinked = open("/persist/overwrite", ZO_RDONLY);
        if (zunlinked < 0 || unlink("/persist/overwrite") != 0 ||
            stat("/persist/overwrite", &info) != -ZE_NOENT) {
            fail("ZRWFS unlink");
        }
        zfd = open("/persist/reuse", ZO_CREAT | ZO_RDWR | ZO_TRUNC);
        if (zfd < 0 || write(zfd, "newslot", 7) != 7) {
            fail("ZRWFS create after unlink");
        }
        close(zfd);
        if (lseek(zunlinked, 0, ZSEEK_SET) != 0 ||
            read(zunlinked, buf, 7) != 7 || memcmp(buf, "renamed", 7) != 0) {
            fail("ZRWFS unlinked open fd");
        }
        close(zunlinked);
        if (lseek(ztarget, 0, ZSEEK_SET) != 0 ||
            read(ztarget, buf, 7) != 7 || memcmp(buf, "olddata", 7) != 0) {
            fail("ZRWFS overwritten target fd after slot reuse");
        }
        close(ztarget);

        if (unlink("/persist/reuse") != 0 ||
            unlink("/etc/motd") != -ZE_ROFS ||
            unlink("/persist") != -ZE_ISDIR ||
            unlink("/persist/never") != -ZE_NOENT ||
            rename("/persist/never", "/persist/x") != -ZE_NOENT ||
            rename("/persist/reuse", "/persist/../moved") != -ZE_INVAL ||
            rename("/persist", "/persist/dir2") != -ZE_ISDIR) {
            fail("ZRWFS rename/unlink error cases");
        }
        puts("init: writable ZRWFS rename/unlink and fd safety ok\n");
    }

    /* File descriptors (and open file offsets) are shared across fork. */
    fd = open("/etc/motd", ZO_RDONLY);
    if (fd < 0) {
        fail("open shared fd");
    }
    int pid = fork();
    if (pid < 0) {
        fail("fork shared fd");
    }
    if (pid == 0) {
        char ch = 0;
        if (read(fd, &ch, 1) != 1 || ch != 'W') {
            _exit(50);
        }
        _exit(0);
    }
    int st_child = 0;
    if (waitpid(pid, &st_child) != pid || st_child != 0) {
        fail("fork shared fd child");
    }
    char ch2 = 0;
    if (read(fd, &ch2, 1) != 1 || ch2 != 'e') {
        fail("shared fd offset");
    }
    close(fd);
    puts("init: fork shares file offsets ok\n");

    fd = open("/etc/motd", ZO_RDONLY);
    if (fd < 0 || fcntl(fd, ZFC_GETFD, 0) != 0 ||
        fcntl(fd, ZFC_GETFL, 0) != ZO_RDONLY) {
        fail("fcntl get flags");
    }
    int dupfd = dup(fd);
    int dup2fd = dup2(fd, 10);
    if (dupfd < 0 || dup2fd != 10 || dup2(fd, fd) != fd) {
        fail("dup descriptors");
    }
    if (fcntl(fd, ZFC_SETFD, ZFD_CLOEXEC) != 0 ||
        fcntl(fd, ZFC_GETFD, 0) != ZFD_CLOEXEC ||
        fcntl(dupfd, ZFC_GETFD, 0) != 0) {
        fail("fcntl descriptor flags");
    }
    if (read(fd, buf, 1) != 1 || buf[0] != 'W' ||
        read(dupfd, buf, 1) != 1 || buf[0] != 'e' ||
        read(dup2fd, buf, 1) != 1 || buf[0] != 'l') {
        fail("dup shared open offset");
    }
    if (fcntl(fd, ZFC_DUPFD, 12) != 12 ||
        fcntl(fd, ZFC_DUPFD, ZEROS_MAX_FDS) != -ZE_INVAL ||
        dup2(fd, ZEROS_MAX_FDS) != -ZE_BADF ||
        fcntl(fd, ZFC_SETFL, 0x10000) != -ZE_INVAL) {
        fail("dup/fcntl bounds");
    }
    close(12);
    close(10);
    close(dupfd);
    puts("init: dup/dup2/fcntl ok\n");

    pid = fork();
    if (pid < 0) {
        fail("fork close-on-exec");
    }
    if (pid == 0) {
        char *cloexec_argv[] = { "child", "cloexec", 0 };
        if (execve("/bin/child", cloexec_argv) < 0) {
            _exit(51);
        }
        _exit(52);
    }
    int cloexec_status = 0;
    if (waitpid(pid, &cloexec_status) != pid || cloexec_status != 0) {
        fail("close-on-exec behavior");
    }
    close(fd);
    puts("init: close-on-exec ok\n");

    int pipefd[2];
    if (pipe((int *)0x1000) != -ZE_FAULT || pipe(pipefd) != 0 ||
        pipefd[0] < 0 || pipefd[1] < 0 || pipefd[0] == pipefd[1]) {
        fail("pipe create and user pointer");
    }
    if (write(pipefd[1], "hello", 5) != 5 ||
        read(pipefd[0], buf, 2) != 2 || memcmp(buf, "he", 2) != 0 ||
        read(pipefd[0], buf, sizeof(buf)) != 3 ||
        memcmp(buf, "llo", 3) != 0 || lseek(pipefd[0], 0, ZSEEK_SET) != -ZE_SPIPE) {
        fail("pipe basic transfer");
    }
    char advance[ZPIPE_BUF_SIZE - 11];
    char advance_out[ZPIPE_BUF_SIZE - 11];
    memset(advance, 'a', sizeof(advance));
    if (write(pipefd[1], advance, sizeof(advance)) != (long)sizeof(advance) ||
        read(pipefd[0], advance_out, sizeof(advance_out)) != (long)sizeof(advance_out) ||
        write(pipefd[1], "abcdefghij", 10) != 10 ||
        read(pipefd[0], buf, sizeof(buf)) != 6 || memcmp(buf, "abcdef", 6) != 0 ||
        read(pipefd[0], buf, sizeof(buf)) != 4 || memcmp(buf, "ghij", 4) != 0) {
        fail("pipe ring wrap");
    }
    close(pipefd[1]);
    if (read(pipefd[0], buf, 1) != 0) {
        fail("pipe EOF");
    }
    close(pipefd[0]);

    if (pipe(pipefd) != 0) {
        fail("pipe fork setup");
    }
    pid = fork();
    if (pid < 0) {
        fail("pipe fork");
    }
    if (pid == 0) {
        close(pipefd[0]);
        int child_write = dup(pipefd[1]);
        close(pipefd[1]);
        if (child_write < 0 || write(child_write, "from child", 10) != 10) {
            _exit(61);
        }
        /* Exit cleanup must drop the last writer and wake the blocked reader. */
        _exit(0);
    }
    close(pipefd[1]);
    if (read(pipefd[0], buf, sizeof(buf)) != 10 ||
        memcmp(buf, "from child", 10) != 0 ||
        read(pipefd[0], buf, 1) != 0) {
        fail("pipe fork/dup/EOF");
    }
    int pipe_status = 0;
    if (waitpid(pid, &pipe_status) != pid || pipe_status != 0) {
        fail("pipe child status");
    }
    close(pipefd[0]);
    puts("init: pipe fork/dup/blocking read/EOF ok\n");

    if (pipe(pipefd) != 0) {
        fail("pipe broken-pipe setup");
    }
    close(pipefd[0]);
    if (write(pipefd[1], "x", 1) != -ZE_PIPE) {
        fail("pipe broken-pipe error");
    }
    close(pipefd[1]);

    if (pipe(pipefd) != 0) {
        fail("pipe blocked-writer close setup");
    }
    pid = fork();
    if (pid < 0) {
        fail("pipe blocked-writer fork");
    }
    if (pid == 0) {
        close(pipefd[0]);
        char blocked_payload[ZPIPE_BUF_SIZE * 2];
        memset(blocked_payload, 'b', sizeof(blocked_payload));
        long wrote = write(pipefd[1], blocked_payload, sizeof(blocked_payload));
        _exit(wrote > 0 && wrote < (long)sizeof(blocked_payload) ? 0 : 63);
    }
    close(pipefd[1]);
    sleep_ms(20);
    close(pipefd[0]);
    pipe_status = 0;
    if (waitpid(pid, &pipe_status) != pid || pipe_status != 0) {
        fail("pipe close wakes blocked writer");
    }

    if (pipe(pipefd) != 0) {
        fail("pipe backpressure setup");
    }
    pid = fork();
    if (pid < 0) {
        fail("pipe backpressure fork");
    }
    if (pid == 0) {
        close(pipefd[0]);
        char payload[ZPIPE_BUF_SIZE + 1];
        memset(payload, 'p', sizeof(payload));
        long wrote = write(pipefd[1], payload, sizeof(payload));
        close(pipefd[1]);
        _exit(wrote == (long)sizeof(payload) ? 0 : 62);
    }
    close(pipefd[1]);
    sleep_ms(20);
    char payload_out[ZPIPE_BUF_SIZE + 1];
    unsigned long received = 0;
    while (received < sizeof(payload_out)) {
        long got = read(pipefd[0], payload_out + received,
                        sizeof(payload_out) - received);
        if (got <= 0) {
            fail("pipe backpressure read");
        }
        received += (unsigned long)got;
    }
    for (unsigned long i = 0; i < sizeof(payload_out); i++) {
        if (payload_out[i] != 'p') {
            fail("pipe backpressure contents");
        }
    }
    pipe_status = 0;
    if (waitpid(pid, &pipe_status) != pid || pipe_status != 0) {
        fail("pipe backpressure child");
    }
    close(pipefd[0]);
    puts("init: pipe bounded buffer/backpressure/EPIPE/close-wakeup ok\n");

    pid = fork();
    if (pid < 0) {
        fail("fork");
    }
    if (pid == 0) {
        puts("init: forked child running\n");
        _exit(42);
    }
    int st = 0;
    int w = waitpid(pid, &st);
    if (w != pid || st != 42) {
        fail("fork/waitpid");
    }
    puts("init: fork+wait ok status=42\n");

    pid = fork();
    if (pid < 0) {
        fail("fork exec");
    }
    if (pid == 0) {
        if (exec("/bin/child") < 0) {
            puts("init: exec failed\n");
        }
        _exit(99);
    }
    st = 0;
    w = waitpid(pid, &st);
    if (w != pid || st != 7) {
        fail("exec/waitpid");
    }
    puts("init: exec child ok status=7\n");

    pid = fork();
    if (pid < 0) {
        fail("fork execve");
    }
    if (pid == 0) {
        char *args[3];
        args[0] = "/bin/cat";
        args[1] = "/etc/motd";
        args[2] = 0;
        (void)execve("/bin/cat", args);
        _exit(98);
    }
    st = 0;
    w = waitpid(pid, &st);
    if (w != pid || st != 0) {
        fail("execve cat");
    }
    puts("init: execve argv + vfs cat ok\n");

    pid = fork();
    if (pid < 0) {
        fail("fork execve max argv");
    }
    if (pid == 0) {
        char *args[17];
        for (int i = 0; i < 16; i++) {
            args[i] = "x";
        }
        args[16] = 0;
        (void)execve("/bin/child", args);
        _exit(97);
    }
    st = 0;
    if (waitpid(pid, &st) != pid || st != 7) {
        fail("execve max argv");
    }
    puts("init: execve max argv ok\n");

    unsigned long t0 = ticks();
    sleep_ms(30);
    if (ticks() - t0 < 2) {
        fail("sleep_ms");
    }
    puts("init: sleep ok\n");

    int pa = fork();
    if (pa < 0) {
        fail("fork worker A");
    }
    if (pa == 0) {
        for (int i = 0; i < 3; i++) {
            puts("init: worker A\n");
            unsigned long t = ticks();
            while (ticks() - t < 2) {
            }
        }
        _exit(11);
    }
    int pb = fork();
    if (pb < 0) {
        fail("fork worker B");
    }
    if (pb == 0) {
        for (int i = 0; i < 3; i++) {
            puts("init: worker B\n");
            unsigned long t = ticks();
            while (ticks() - t < 2) {
            }
        }
        _exit(12);
    }
    st = 0;
    if (waitpid(pa, &st) != pa || st != 11) {
        fail("worker A wait");
    }
    st = 0;
    if (waitpid(pb, &st) != pb || st != 12) {
        fail("worker B wait");
    }
    puts("init: scheduler preemption ok\n");

    volatile int local_value = 77;
    pid = fork();
    if (pid < 0) {
        fail("fork isolation");
    }
    if (pid == 0) {
        local_value = 88;
        _exit(0);
    }
    st = 0;
    if (waitpid(pid, &st) != pid || st != 0 || local_value != 77) {
        fail("address space isolation");
    }
    puts("init: address space isolation ok\n");

    pid = fork();
    if (pid < 0) {
        fail("fork fault child");
    }
    if (pid == 0) {
        volatile int *kernel_mem = (volatile int *)0x100000;
        (void)*kernel_mem;
        _exit(1);
    }
    st = 0;
    if (waitpid(pid, &st) != pid || st != 142) {
        fail("kernel protection");
    }
    puts("init: kernel page protection ok\n");

    int orphan_parent = fork();
    if (orphan_parent < 0) {
        fail("fork orphan parent");
    }
    if (orphan_parent == 0) {
        int orphan_child = fork();
        if (orphan_child < 0) {
            _exit(31);
        }
        if (orphan_child == 0) {
            sleep_ms(300);
            _exit(0);
        }
        _exit(0);
    }
    st = 0;
    if (waitpid(orphan_parent, &st) != orphan_parent || st != 0) {
        fail("wait orphan parent");
    }
    puts("init: orphan child reparented for cleanup\n");

    int original_pgid = getpgid(0);
    if (original_pgid < 0 || setpgid(0, 0) != 0 ||
        getpgid(0) != getpid()) {
        fail("process group setup");
    }
    pid = fork();
    if (pid < 0) {
        fail("fork setsid child");
    }
    if (pid == 0) {
        int sid = setsid();
        _exit(sid == getpid() && getpgid(0) == getpid() ? 0 : 41);
    }
    st = 0;
    if (waitpid(pid, &st) != pid || st != 0) {
        fail("setsid child");
    }
    puts("init: process group/session setup ok\n");

    pid = fork();
    if (pid < 0) {
        fail("fork process-group signal");
    }
    if (pid == 0) {
        sleep_ms(500);
        _exit(42);
    }
    if (setpgid(pid, pid) != 0 || tcsetpgrp(0, pid) != 0 ||
        tcgetpgrp(0) != pid || kill(-pid, ZSIGINT) != 0 ||
        waitpid(pid, &st) != pid || st != 128 + ZSIGINT ||
        tcsetpgrp(0, getpgid(0)) != 0) {
        fail("process-group signal");
    }
    puts("init: process-group signal/terminal owner ok\n");

    pid = fork();
    if (pid < 0) {
        fail("fork stopped child");
    }
    if (pid == 0) {
        for (;;) {
            sleep_ms(20);
        }
    }
    if (waitpid_options(pid, &st, ZWNOHANG | ZWUNTRACED) != 0 ||
        kill(pid, ZSIGSTOP) != 0 ||
        waitpid_options(pid, &st, ZWUNTRACED) != pid ||
        !ZWIFSTOPPED(st) || ZWSTOPSIG(st) != ZSIGSTOP ||
        kill(pid, ZSIGCONT) != 0 || kill(pid, ZSIGTERM) != 0 ||
        waitpid(pid, &st) != pid || st != 128 + ZSIGTERM) {
        fail("stop/continue waitpid semantics");
    }
    puts("init: stop/continue waitpid semantics ok\n");

    struct zeros_sigaction ignore_term = {
        .handler = ZSIG_IGN,
        .mask = 0,
        .flags = 0,
        .restorer = 0
    };
    struct zeros_sigaction old_term;
    if (syscall6(SYS_SIGACTION, ZSIGTERM, 0x100000, 0, 0, 0, 0) !=
        -ZE_FAULT) {
        fail("sigaction user pointer validation");
    }
    if (sigaction(ZSIGTERM, &ignore_term, &old_term) != 0) {
        fail("sigaction ignore");
    }
    pid = fork();
    if (pid < 0) {
        fail("fork ignored signal");
    }
    if (pid == 0) {
        sleep_ms(300);
        _exit(23);
    }
    if (kill(pid, ZSIGTERM) != 0 || waitpid(pid, &st) != pid || st != 23) {
        fail("ignored signal disposition");
    }
    if (sigaction(ZSIGTERM, &old_term, 0) != 0) {
        fail("sigaction restore");
    }

    pid = fork();
    if (pid < 0) {
        fail("fork default signal");
    }
    if (pid == 0) {
        sleep_ms(1000);
        _exit(24);
    }
    if (kill(pid, ZSIGTERM) != 0 || waitpid(pid, &st) != pid ||
        st != 128 + ZSIGTERM) {
        fail("default signal delivery/cleanup");
    }

    struct zeros_sigaction caught_term = {
        .handler = (unsigned long)record_signal,
        .mask = (1UL << ZSIGKILL) | (1UL << ZSIGSTOP),
        .flags = 0,
        .restorer = 0
    };
    struct zeros_sigaction installed_term;
    if (sigaction(ZSIGTERM, &caught_term, 0) != 0 ||
        sigaction(ZSIGTERM, 0, &installed_term) != 0 ||
        installed_term.handler != (unsigned long)record_signal ||
        installed_term.mask != 0 || installed_term.restorer == 0) {
        fail("sigaction handler install");
    }
    handled_signal = 0;
    pid = fork();
    if (pid < 0) {
        fail("fork caught signal");
    }
    if (pid == 0) {
        sleep_ms(100);
        (void)kill(getppid(), ZSIGTERM);
        _exit(0);
    }
    if (waitpid(pid, &st) != -ZE_INTR || handled_signal != ZSIGTERM) {
        fail("caught signal/wait interruption");
    }
    if (waitpid(pid, &st) != pid || st != 0) {
        fail("sigreturn restored wait context");
    }
    puts("init: signal disposition/delivery/return/wakeup ok\n");

    puts("init: ALL TESTS PASSED\n");
    return 0;
}
