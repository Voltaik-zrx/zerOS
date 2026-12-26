#include <zeros/unistd.h>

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

    int pid = fork();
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
        if (exec("child") < 0) {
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

    puts("init: ALL TESTS PASSED\n");
    return 0;
}
