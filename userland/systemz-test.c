#include <zeros/unistd.h>

static void say(const char *a, const char *b)
{
    puts("systemz-test: ");
    puts(a);
    if (b != 0) {
        putchar(' ');
        puts(b);
    }
    putchar('\n');
}

static void append_str(char *dst, int *pos, const char *s)
{
    while (*s != '\0') {
        dst[(*pos)++] = *s++;
    }
}

static void append_line(const char *path, const char *tag)
{
    int fd = open(path, ZO_CREAT | ZO_WRONLY | ZO_APPEND);
    if (fd >= 0) {
        (void)write(fd, tag, strlen(tag));
        (void)write(fd, "\n", 1);
        close(fd);
    }
}


static void print_uid(void)
{
    puts("systemz-test: uid ");
    put_int((long)getuid());
    putchar('\n');
}

static int run_prog(const char *path, const char *a, const char *b)
{
    int pid = fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        char *av[4];
        int i = 0;
        av[i++] = (char *)path;
        if (a != 0) {
            av[i++] = (char *)a;
        }
        if (b != 0) {
            av[i++] = (char *)b;
        }
        av[i] = 0;
        (void)execve(path, av);
        puts("systemz-test: exec failed\n");
        _exit(127);
    }
    int status = 0;
    int rc;
    do {
        rc = waitpid(pid, &status);
    } while (rc == -ZE_INTR);
    return rc == pid ? status : -1;
}

int main(int argc, char **argv)
{
    const char *mode = (argc > 1) ? argv[1] : "demo";
    const char *arg = (argc > 2) ? argv[2] : 0;

    if (strcmp(mode, "demo") == 0) {
        say("demo", arg ? arg : "running");
        for (;;) {
            sleep_ms(1000);
        }
    }
    if (strcmp(mode, "mark") == 0) {
        const char *path = (argc > 3) ? argv[3] : "/run/systemz/order.txt";
        append_line(path, arg ? arg : "mark");
        say("mark", arg ? arg : "done");
        for (;;) {
            sleep_ms(1000);
        }
    }
    if (strcmp(mode, "fail") == 0) {
        say("fail", arg);
        sleep_ms(50);
        return 7;
    }
    if (strcmp(mode, "exit0") == 0) {
        say("exit0", arg);
        sleep_ms(120);
        return 0;
    }
    if (strcmp(mode, "echo-args") == 0) {
        say("args", arg);
        for (int i = 3; i < argc; i++) {
            puts("systemz-test: arg ");
            puts(argv[i]);
            putchar('\n');
        }
        for (;;) {
            sleep_ms(1000);
        }
    }
    if (strcmp(mode, "spam") == 0) {
        for (int i = 0; i < 400; i++) {
            (void)write(1, "systemz-test: spam line for rotation check 0123456789\n", 54);
        }
        say("spam", "done");
        for (;;) {
            sleep_ms(1000);
        }
    }
    if (strcmp(mode, "ignore-term") == 0) {
        struct zeros_sigaction sa;
        sa.handler = ZSIG_IGN;
        sa.mask = 0;
        sa.flags = 0;
        sa.restorer = 0;
        (void)sigaction(ZSIGTERM, &sa, 0);
        say("ignore-term", arg);
        for (;;) {
            sleep_ms(1000);
        }
    }
    if (strcmp(mode, "ipc-bad") == 0) {
        int fd = open("/run/systemz/ipc/bad.req", ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
        if (fd >= 0) {
            (void)write(fd, "this is not a valid request\n", 28);
            close(fd);
            say("ipc-bad", "written");
            return 0;
        }
        return 1;
    }
    if (strcmp(mode, "ipc-unauth") == 0) {
        int fd = open("/run/systemz/ipc/999.req", ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
        if (fd >= 0) {
            const char *req = "SZ1\ntoken 1-1\ncmd reboot\narg \n";
            (void)write(fd, req, strlen(req));
            close(fd);
            say("ipc-unauth", "written");
            return 0;
        }
        return 1;
    }
    if (strcmp(mode, "reboot-denied") == 0) {
        int r1 = reboot_system();
        int r2 = poweroff_system();
        puts("systemz-test: reboot=");
        put_int(r1);
        puts(" poweroff=");
        put_int(r2);
        putchar('\n');
        return (r1 < 0 && r2 < 0) ? 0 : 1;
    }

    if (strcmp(mode, "uid") == 0) {
        print_uid();
        for (;;) {
            sleep_ms(1000);
        }
    }
    if (strcmp(mode, "lowpriv-cli") == 0) {
        print_uid();
        int stop_st = run_prog("/bin/systemz", "stop", "hello");
        puts("systemz-test: stop-exit ");
        put_int(stop_st);
        putchar('\n');
        int status_st = run_prog("/bin/systemz", "status", "hello");
        puts("systemz-test: status-exit ");
        put_int(status_st);
        putchar('\n');
        for (;;) {
            sleep_ms(1000);
        }
    }
    if (strcmp(mode, "stat") == 0) {
        if (arg == 0) {
            say("stat", "missing path");
            return 2;
        }
        struct zeros_stat st;
        int rc = stat(arg, &st);
        if (rc != 0) {
            puts("systemz-test: stat error ");
            put_int(rc);
            putchar('\n');
            return 1;
        }
        puts("systemz-test: stat ");
        puts(arg);
        putchar(' ');
        put_int((long)st.size);
        putchar('\n');
        return 0;
    }
    if (strcmp(mode, "logstat") == 0) {
        int fd = open("/var/log/systemz", ZO_RDONLY);
        if (fd < 0) {
            say("logstat", "open-failed");
            return 1;
        }
        struct zeros_dirent ents[8];
        long total = 0;
        for (;;) {
            long n = getdents(fd, ents, sizeof(ents));
            if (n <= 0) {
                break;
            }
            long count = n / (long)sizeof(ents[0]);
            for (long i = 0; i < count; i++) {
                char path[128];
                int pos = 0;
                append_str(path, &pos, "/var/log/systemz/");
                append_str(path, &pos, ents[i].name);
                path[pos] = '\0';
                struct zeros_stat st;
                if (stat(path, &st) == 0) {
                    total += (long)st.size;
                    puts("systemz-test: logfile ");
                    puts(ents[i].name);
                    putchar(' ');
                    put_int((long)st.size);
                    putchar('\n');
                }
            }
        }
        close(fd);
        puts("systemz-test: logtotal ");
        put_int(total);
        putchar('\n');
        return 0;
    }
    if (strcmp(mode, "stale-files") == 0) {
        int fd = open("/run/systemz/ipc/stale.res",
                      ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
        if (fd >= 0) {
            (void)write(fd, "stale\n", 6);
            close(fd);
        }
        fd = open("/run/systemz/notify/stale.ready",
                  ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
        if (fd >= 0) {
            (void)write(fd, "READY=1\n", 8);
            close(fd);
        }
        say("stale-files", "written");
        return 0;
    }

    if (strcmp(mode, "notify") == 0) {
        unsigned int delay = 150;
        if (arg != 0) {
            unsigned int value = 0;
            const char *p = arg;
            while (*p >= '0' && *p <= '9') {
                value = value * 10 + (unsigned int)(*p - '0');
                p++;
            }
            if (p != arg && *p == '\0') {
                delay = value;
            }
        }
        say("notify", "waiting");
        sleep_ms(delay);
        char path[64];
        int pos = 0;
        append_str(path, &pos, "/run/systemz/notify/");
        char digits[16];
        int nd = 0;
        int pid = getpid();
        if (pid <= 0) {
            pid = 0;
        }
        if (pid == 0) {
            digits[nd++] = '0';
        } else {
            while (pid > 0 && nd < (int)sizeof(digits)) {
                digits[nd++] = (char)('0' + (pid % 10));
                pid /= 10;
            }
        }
        for (int i = nd - 1; i >= 0; i--) {
            path[pos++] = digits[i];
        }
        append_str(path, &pos, ".ready");
        path[pos] = '\0';
        int fd = open(path, ZO_CREAT | ZO_WRONLY | ZO_TRUNC);
        if (fd >= 0) {
            (void)write(fd, "READY=1\n", 8);
            close(fd);
            say("notify", "ready");
        } else {
            say("notify", "write-failed");
        }
        for (;;) {
            sleep_ms(1000);
        }
    }
    if (strcmp(mode, "notify-timeout") == 0) {
        say("notify-timeout", "waiting");
        for (;;) {
            sleep_ms(1000);
        }
    }
    if (strcmp(mode, "oneshot-ok") == 0) {
        say("oneshot-ok", "running");
        sleep_ms(150);
        say("oneshot-ok", "done");
        return 0;
    }
    if (strcmp(mode, "oneshot-fail") == 0) {
        say("oneshot-fail", "failing");
        return 9;
    }
    say("unknown-mode", mode);
    return 2;
}
