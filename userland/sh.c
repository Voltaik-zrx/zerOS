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

static int command_path(const char *cmd, char *path)
{
    if (strchr(cmd, '/') != 0) {
        unsigned long len = strlen(cmd) + 1;
        if (len > ZEROS_PATH_MAX) {
            return -ZE_NAMETOOLONG;
        }
        memcpy(path, cmd, len);
    } else {
        unsigned long len = strlen(cmd);
        if (len + 6 > ZEROS_PATH_MAX) {
            return -ZE_NAMETOOLONG;
        }
        memcpy(path, "/bin/", 5);
        memcpy(path + 5, cmd, len + 1);
    }
    return 0;
}

static void execute_command(int argc, char **argv)
{
    int builtin = run_builtin(argc, argv);
    if (builtin >= 0) {
        _exit(builtin == 1 ? 0 : builtin);
    }

    char path[ZEROS_PATH_MAX];
    int rc = command_path(argv[0], path);
    if (rc < 0) {
        print_error("name too long", argv[0], rc);
        _exit(127);
    }
    (void)execve(path, argv);
    puts("sh: ");
    puts(argv[0]);
    puts(": not found\n");
    _exit(127);
}

static void report_status(const char *cmd, int status)
{
    if (status != 0) {
        puts("sh: ");
        puts(cmd);
        puts(" exited with status ");
        put_int(status);
        putchar('\n');
    }
}

static int wait_for_command(int pid, const char *cmd)
{
    int status = 0;
    int w = waitpid(pid, &status);
    if (w < 0) {
        print_error("waitpid", cmd, w);
        return 127;
    }
    report_status(cmd, status);
    return status;
}

static void run_external(int argc, char **argv)
{
    int pid = fork();
    if (pid < 0) {
        print_error("fork", argv[0], pid);
        return;
    }
    if (pid == 0) {
        execute_command(argc, argv);
    }
    (void)wait_for_command(pid, argv[0]);
}

static int run_pipeline(int left_argc, char **left_argv,
                        int right_argc, char **right_argv)
{
    int fds[2];
    int rc = pipe(fds);
    if (rc < 0) {
        print_error("pipe", 0, rc);
        return 127;
    }

    int left_pid = fork();
    if (left_pid < 0) {
        close(fds[0]);
        close(fds[1]);
        print_error("fork", left_argv[0], left_pid);
        return 127;
    }
    if (left_pid == 0) {
        if (dup2(fds[1], 1) < 0) {
            _exit(126);
        }
        close(fds[0]);
        close(fds[1]);
        execute_command(left_argc, left_argv);
    }

    int right_pid = fork();
    if (right_pid < 0) {
        close(fds[0]);
        close(fds[1]);
        print_error("fork", right_argv[0], right_pid);
        (void)wait_for_command(left_pid, left_argv[0]);
        return 127;
    }
    if (right_pid == 0) {
        if (dup2(fds[0], 0) < 0) {
            _exit(126);
        }
        close(fds[0]);
        close(fds[1]);
        execute_command(right_argc, right_argv);
    }

    close(fds[0]);
    close(fds[1]);
    int left_status = 0;
    if (waitpid(left_pid, &left_status) < 0) {
        print_error("waitpid", left_argv[0], -ZE_CHILD);
    }
    return wait_for_command(right_pid, right_argv[0]);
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

        char *pipe_token = strchr(line, '|');
        if (pipe_token != 0) {
            if (strchr(pipe_token + 1, '|') != 0) {
                puts("sh: one pipe per command line is supported\n");
                continue;
            }
            *pipe_token = '\0';
            char *left_argv[ARGS_MAX];
            char *right_argv[ARGS_MAX];
            int left_argc = parse_words(line, left_argv, ARGS_MAX);
            int right_argc = parse_words(pipe_token + 1, right_argv, ARGS_MAX);
            if (left_argc <= 0 || right_argc <= 0) {
                puts("sh: expected a command on both sides of |\n");
                continue;
            }
            (void)run_pipeline(left_argc, left_argv, right_argc, right_argv);
            continue;
        }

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
