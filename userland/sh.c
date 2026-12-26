#include <zeros/unistd.h>

#define LINE_MAX 128
#define ARGS_MAX 8

static void print_error(const char *prefix, const char *arg, long err)
{
    puts("sh: ");
    if (arg != 0) {
        puts(arg);
        puts(": ");
    }
    puts(prefix);
    puts(" ");
    put_int(err);
    puts("\n");
}

static void print_help(void)
{
    puts("sh: builtins: cd [DIR], pwd, echo ARGS..., help, exit\n");
    puts("sh: external commands live in /bin (cat, ls, sh, init, child)\n");
}

static int run_builtin(int argc, char **argv)
{
    if (strcmp(argv[0], "exit") == 0) {
        puts("sh: bye\n");
        return 1;
    }
    if (strcmp(argv[0], "help") == 0) {
        print_help();
        return 0;
    }
    if (strcmp(argv[0], "echo") == 0) {
        for (int i = 1; i < argc; i++) {
            if (i > 1) {
                putchar(' ');
            }
            puts(argv[i]);
        }
        putchar('\n');
        return 0;
    }
    if (strcmp(argv[0], "pwd") == 0) {
        char cwd[ZEROS_PATH_MAX];
        long n = getcwd(cwd, sizeof(cwd));
        if (n < 0) {
            print_error("getcwd", 0, n);
        } else {
            puts(cwd);
            putchar('\n');
        }
        return 0;
    }
    if (strcmp(argv[0], "cd") == 0) {
        const char *path = (argc > 1) ? argv[1] : "/";
        int rc = chdir(path);
        if (rc < 0) {
            print_error("chdir", path, rc);
        }
        return 0;
    }
    return -1;
}

static int is_builtin(const char *cmd)
{
    return strcmp(cmd, "exit") == 0 || strcmp(cmd, "help") == 0 ||
           strcmp(cmd, "echo") == 0 || strcmp(cmd, "pwd") == 0 ||
           strcmp(cmd, "cd") == 0;
}

static int parse_words(char *line, char **argv, int max)
{
    int argc = 0;
    char *p = line;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        if (argc >= max) {
            return -1;
        }
        argv[argc++] = p;
        while (*p != '\0' && *p != ' ' && *p != '\t') {
            p++;
        }
        if (*p != '\0') {
            *p++ = '\0';
        }
    }
    return argc;
}

static void run_external(int argc, char **argv)
{
    (void)argc;
    char path[ZEROS_PATH_MAX];
    const char *cmd = argv[0];
    if (strchr(cmd, '/') != 0) {
        unsigned long len = strlen(cmd) + 1;
        if (len > sizeof(path)) {
            print_error("name too long", cmd, -ZE_NAMETOOLONG);
            return;
        }
        memcpy(path, cmd, len);
    } else {
        unsigned long len = strlen(cmd);
        if (len + 6 > sizeof(path)) {
            print_error("name too long", cmd, -ZE_NAMETOOLONG);
            return;
        }
        memcpy(path, "/bin/", 5);
        memcpy(path + 5, cmd, len + 1);
    }

    int pid = fork();
    if (pid < 0) {
        print_error("fork", cmd, pid);
        return;
    }
    if (pid == 0) {
        (void)execve(path, argv);
        puts("sh: ");
        puts(cmd);
        puts(": not found\n");
        _exit(127);
    }
    int status = 0;
    int w = waitpid(pid, &status);
    if (w < 0) {
        print_error("waitpid", cmd, w);
    } else if (status != 0) {
        puts("sh: ");
        puts(cmd);
        puts(" exited with status ");
        put_int(status);
        putchar('\n');
    }
}

int main(void)
{
    puts("sh: ZerOS user shell (type 'help' for commands)\n");
    for (;;) {
        puts("zsh> ");
        char line[LINE_MAX];
        int len = 0;
        int aborted = 0;
        for (;;) {
            char c = 0;
            long n = read(0, &c, 1);
            if (n <= 0) {
                if (n < 0) {
                    puts("\nsh: read error ");
                    put_int(n);
                    putchar('\n');
                    return 1;
                }
                continue;
            }
            if (c == '\r' || c == '\n') {
                putchar('\n');
                break;
            }
            if (c == 0x03) {
                puts("^C\n");
                len = 0;
                aborted = 1;
                break;
            }
            if (c == 0x7F || c == 0x08) {
                if (len > 0) {
                    len--;
                    puts("\b \b");
                }
                continue;
            }
            if (c >= 0x20 && c < 0x7F && len < LINE_MAX - 1) {
                line[len++] = c;
                putchar(c);
            }
        }
        if (aborted) {
            continue;
        }
        line[len] = '\0';

        char *argv[ARGS_MAX];
        int argc = parse_words(line, argv, ARGS_MAX);
        if (argc < 0) {
            puts("sh: too many arguments\n");
            continue;
        }
        if (argc == 0) {
            continue;
        }
        if (is_builtin(argv[0])) {
            if (run_builtin(argc, argv)) {
                return 0;
            }
            continue;
        }
        run_external(argc, argv);
    }
}
