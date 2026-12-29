#include "systemz-core.h"

#define RECOVERY_LINE_MAX 192

static volatile int recovery_interrupted;

static void on_interrupt(int sig)
{
    (void)sig;
    recovery_interrupted = 1;
}

static void print_usage(void)
{
    puts("recovery shell commands:\n");
    puts("  help\n");
    puts("  version\n");
    puts("  list\n");
    puts("  status <service>\n");
    puts("  start|stop|restart|enable|disable <service>\n");
    puts("  shell\n");
    puts("  reboot\n");
    puts("  poweroff\n");
    puts("  exit|quit\n");
}

static int run_wait(int pid)
{
    int status = 0;
    int rc;
    for (;;) {
        rc = waitpid(pid, &status);
        if (rc == -ZE_INTR) {
            recovery_interrupted = 0;
            continue;
        }
        break;
    }
    return (rc == pid) ? status : -1;
}

static int run_program(const char *path, char *const argv[])
{
    int pid = fork();
    if (pid < 0) {
        puts("recovery: fork failed\n");
        return -1;
    }
    if (pid == 0) {
        (void)execve(path, argv);
        puts("recovery: exec failed\n");
        _exit(127);
    }
    return run_wait(pid);
}

static int run_systemz(const char *cmd, const char *arg)
{
    char *av[4];
    int i = 0;
    av[i++] = (char *)"/bin/systemz";
    av[i++] = (char *)cmd;
    if (arg != 0) {
        av[i++] = (char *)arg;
    }
    av[i] = 0;
    return run_program("/bin/systemz", av);
}

static int read_line(char *line, int cap)
{
    int len = 0;
    for (;;) {
        char c = 0;
        long n = read(0, &c, 1);
        if (n == -ZE_INTR && recovery_interrupted) {
            recovery_interrupted = 0;
            puts("^C\n");
            line[0] = '\0';
            return -2;
        }
        if (n == 0) {
            return -1;
        }
        if (n < 0) {
            if (n == -ZE_INTR) {
                recovery_interrupted = 0;
                continue;
            }
            puts("\nrecovery: read error ");
            put_int(n);
            putchar('\n');
            return -1;
        }
        if (c == '\r' || c == '\n') {
            putchar('\n');
            line[len] = '\0';
            return len;
        }
        if (c == 0x03) {
            puts("^C\n");
            len = 0;
            line[0] = '\0';
            return -2;
        }
        if (c == 0x04 && len == 0) {
            return -1;
        }
        if (c == 0x7F || c == '\b') {
            if (len > 0) {
                len--;
                puts("\b \b");
            }
            continue;
        }
        if (c >= 0x20 && c < 0x7F && len < cap - 1) {
            line[len++] = c;
            putchar(c);
        }
    }
}

static int is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static char *trim_line(char *s)
{
    while (is_space(*s)) {
        s++;
    }
    unsigned long len = sz_strlen(s);
    while (len > 0 && is_space(s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static int split_command(char *line, char **cmd_out, char **arg_out)
{
    char *p = line;
    while (*p != '\0' && !is_space(*p)) {
        p++;
    }
    char *cmd = line;
    if (*p != '\0') {
        *p++ = '\0';
        while (is_space(*p)) {
            p++;
        }
    }
    char *arg = p;
    int has_extra = 0;
    if (*arg != '\0') {
        while (*p != '\0' && !is_space(*p)) {
            p++;
        }
        if (*p != '\0') {
            *p++ = '\0';
            while (is_space(*p)) {
                p++;
            }
            if (*p != '\0') {
                has_extra = 1;
            }
        }
    }
    *cmd_out = cmd;
    *arg_out = (*arg != '\0') ? arg : 0;
    return has_extra;
}

static int command_needs_arg(const char *cmd)
{
    return sz_strcmp(cmd, "status") == 0 ||
           sz_strcmp(cmd, "start") == 0 ||
           sz_strcmp(cmd, "stop") == 0 ||
           sz_strcmp(cmd, "restart") == 0 ||
           sz_strcmp(cmd, "enable") == 0 ||
           sz_strcmp(cmd, "disable") == 0;
}

static int command_no_arg(const char *cmd)
{
    return sz_strcmp(cmd, "help") == 0 ||
           sz_strcmp(cmd, "version") == 0 ||
           sz_strcmp(cmd, "list") == 0 ||
           sz_strcmp(cmd, "shell") == 0 ||
           sz_strcmp(cmd, "reboot") == 0 ||
           sz_strcmp(cmd, "poweroff") == 0 ||
           sz_strcmp(cmd, "exit") == 0 ||
           sz_strcmp(cmd, "quit") == 0;
}

int main(void)
{
    (void)setsid();
    struct zeros_sigaction sigint_action;
    memset(&sigint_action, 0, sizeof(sigint_action));
    sigint_action.handler = (unsigned long)on_interrupt;
    (void)sigaction(ZSIGINT, &sigint_action, 0);

    puts("SystemZ " SZ_VERSION " recovery shell\n");

    char line[RECOVERY_LINE_MAX];
    for (;;) {
        puts("recovery> ");
        int len = read_line(line, sizeof(line));
        if (len < 0) {
            if (len == -1) {
                return 0;
            }
            continue;
        }
        char *cmd = 0;
        char *arg = 0;
        int extra = split_command(trim_line(line), &cmd, &arg);
        if (cmd == 0 || cmd[0] == '\0') {
            continue;
        }
        if (sz_strcmp(cmd, "exit") == 0 || sz_strcmp(cmd, "quit") == 0) {
            if (extra || arg != 0) {
                puts("recovery: unexpected argument\n");
                continue;
            }
            return 0;
        }
        if (sz_strcmp(cmd, "help") == 0) {
            if (extra || arg != 0) {
                puts("recovery: unexpected argument\n");
                continue;
            }
            print_usage();
            continue;
        }
        if (sz_strcmp(cmd, "version") == 0) {
            if (extra || arg != 0) {
                puts("recovery: unexpected argument\n");
                continue;
            }
            puts("SystemZ " SZ_VERSION "\n");
            continue;
        }
        if (sz_strcmp(cmd, "shell") == 0) {
            if (extra || arg != 0) {
                puts("recovery: unexpected argument\n");
                continue;
            }
            char *sh_argv[2];
            sh_argv[0] = (char *)"sh";
            sh_argv[1] = 0;
            (void)run_program("/bin/sh", sh_argv);
            (void)tcsetpgrp(0, getpid());
            continue;
        }
        if (command_needs_arg(cmd)) {
            if (arg == 0 || extra) {
                puts("recovery: usage: ");
                puts(cmd);
                puts(" <service>\n");
                continue;
            }
            (void)run_systemz(cmd, arg);
            continue;
        }
        if (command_no_arg(cmd)) {
            if (extra || arg != 0) {
                puts("recovery: unexpected argument\n");
                continue;
            }
            (void)run_systemz(cmd, 0);
            continue;
        }
        puts("recovery: unknown command: ");
        puts(cmd);
        puts(" (type 'help')\n");
    }
    return 0;
}
