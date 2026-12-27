#include <zeros/unistd.h>

#define LINE_MAX 128
#define ARGS_MAX 8
#define JOB_MAX 8
#define JOB_PIDS 2

struct shell_job {
    int used;
    int id;
    int pgid;
    int pids[JOB_PIDS];
    int active[JOB_PIDS];
    int child_stopped[JOB_PIDS];
    int stopped;
    char command[LINE_MAX];
    char names[JOB_PIDS][32];
};

static volatile int shell_interrupted;
static struct shell_job jobs[JOB_MAX];
static int next_job_id = 1;
static int shell_pgid;
static void report_status(const char *cmd, int status);

static int active_children(const struct shell_job *job)
{
    int count = 0;
    for (int i = 0; i < JOB_PIDS; i++) {
        count += job->active[i] != 0;
    }
    return count;
}

static struct shell_job *add_job(int pgid, int first_pid, int second_pid,
                                 const char *command,
                                 const char *first_name,
                                 const char *second_name)
{
    for (int i = 0; i < JOB_MAX; i++) {
        if (jobs[i].used) {
            continue;
        }
        struct shell_job *job = &jobs[i];
        memset(job, 0, sizeof(*job));
        job->used = 1;
        job->id = next_job_id++;
        if (next_job_id > 999) {
            next_job_id = 1;
        }
        job->pgid = pgid;
        job->pids[0] = first_pid;
        job->active[0] = 1;
        if (second_pid > 0) {
            job->pids[1] = second_pid;
            job->active[1] = 1;
        }
        unsigned long len = strlen(command);
        if (len >= sizeof(job->command)) {
            len = sizeof(job->command) - 1;
        }
        memcpy(job->command, command, len);
        job->command[len] = '\0';
        len = strlen(first_name);
        if (len >= sizeof(job->names[0])) {
            len = sizeof(job->names[0]) - 1;
        }
        memcpy(job->names[0], first_name, len);
        job->names[0][len] = '\0';
        if (second_name != 0) {
            len = strlen(second_name);
            if (len >= sizeof(job->names[1])) {
                len = sizeof(job->names[1]) - 1;
            }
            memcpy(job->names[1], second_name, len);
            job->names[1][len] = '\0';
        }
        return job;
    }
    return 0;
}

static void refresh_job(struct shell_job *job)
{
    if (!job->used) {
        return;
    }
    for (int i = 0; i < JOB_PIDS; i++) {
        if (!job->active[i] || job->child_stopped[i]) {
            continue;
        }
        int status = 0;
        int rc = waitpid_options(job->pids[i], &status,
                                 ZWNOHANG | ZWUNTRACED);
        if (rc == job->pids[i]) {
            if (ZWIFSTOPPED(status)) {
                job->child_stopped[i] = 1;
            } else {
                job->active[i] = 0;
            }
        }
    }
    job->stopped = active_children(job) != 0;
    for (int i = 0; i < JOB_PIDS; i++) {
        if (job->active[i] && !job->child_stopped[i]) {
            job->stopped = 0;
        }
    }
}

static int parse_job_id(const char *value)
{
    if (value == 0) {
        return -1;
    }
    if (*value == '%') {
        value++;
    }
    if (*value == '\0') {
        return -2;
    }
    int id = 0;
    while (*value != '\0') {
        if (*value < '0' || *value > '9') {
            return -2;
        }
        id = id * 10 + (*value++ - '0');
        if (id > 999) {
            return -2;
        }
    }
    return id;
}

static struct shell_job *select_job(const char *arg)
{
    int id = parse_job_id(arg);
    struct shell_job *latest = 0;
    for (int i = 0; i < JOB_MAX; i++) {
        if (!jobs[i].used) {
            continue;
        }
        if (id > 0 && jobs[i].id == id) {
            return &jobs[i];
        }
        if (id == -1 && (latest == 0 || jobs[i].id > latest->id)) {
            latest = &jobs[i];
        }
    }
    if (id == -2) {
        puts("sh: expected a job number like %1\n");
        return 0;
    }
    if (latest == 0) {
        puts("sh: no such job\n");
    }
    return latest;
}

static void print_job(const struct shell_job *job, const char *state)
{
    putchar('[');
    put_int(job->id);
    puts("] ");
    puts(state);
    puts(" ");
    puts(job->command);
    putchar('\n');
}

static int wait_job(struct shell_job *job)
{
    for (int i = 0; i < JOB_PIDS; i++) {
        if (!job->active[i]) {
            continue;
        }
        int status = 0;
        int rc;
        do {
            rc = waitpid_options(job->pids[i], &status, ZWUNTRACED);
        } while (rc == -ZE_INTR);
        if (rc < 0) {
            job->active[i] = 0;
            continue;
        }
        if (ZWIFSTOPPED(status)) {
            job->child_stopped[i] = 1;
        } else {
            report_status(job->names[i], status);
            job->active[i] = 0;
            job->child_stopped[i] = 0;
        }
    }
    refresh_job(job);
    return job->stopped;
}

static void resume_job(struct shell_job *job)
{
    (void)kill(-job->pgid, ZSIGCONT);
    job->stopped = 0;
    for (int i = 0; i < JOB_PIDS; i++) {
        job->child_stopped[i] = 0;
    }
}

static int builtin_jobs(void)
{
    int any = 0;
    for (int i = 0; i < JOB_MAX; i++) {
        if (!jobs[i].used) {
            continue;
        }
        refresh_job(&jobs[i]);
        any = 1;
        print_job(&jobs[i], active_children(&jobs[i]) == 0 ? "Done" :
                  (jobs[i].stopped ? "Stopped" : "Running"));
        if (active_children(&jobs[i]) == 0) {
            jobs[i].used = 0;
        }
    }
    if (!any) {
        puts("sh: no jobs\n");
    }
    return 0;
}

static int builtin_bg(const char *arg)
{
    struct shell_job *job = select_job(arg);
    if (job == 0) {
        return 0;
    }
    refresh_job(job);
    if (active_children(job) == 0) {
        print_job(job, "Done");
        job->used = 0;
        return 0;
    }
    resume_job(job);
    print_job(job, "Running");
    return 0;
}

static int builtin_fg(const char *arg)
{
    struct shell_job *job = select_job(arg);
    if (job == 0) {
        return 0;
    }
    refresh_job(job);
    if (active_children(job) == 0) {
        print_job(job, "Done");
        job->used = 0;
        return 0;
    }
    (void)tcsetpgrp(0, job->pgid);
    if (job->stopped) {
        resume_job(job);
    }
    int stopped = wait_job(job);
    (void)tcsetpgrp(0, shell_pgid);
    if (active_children(job) == 0) {
        job->used = 0;
    } else if (stopped) {
        print_job(job, "Stopped");
    }
    return 0;
}

static void on_interrupt(int sig)
{
    (void)sig;
    shell_interrupted = ZSIGINT;
}

static void on_stop(int sig)
{
    (void)sig;
    shell_interrupted = ZSIGTSTP;
}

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
    puts("sh: job control: jobs, fg [%job], bg [%job], command &\n");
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
    if (strcmp(argv[0], "jobs") == 0) {
        return builtin_jobs();
    }
    if (strcmp(argv[0], "fg") == 0) {
        return builtin_fg(argc > 1 ? argv[1] : 0);
    }
    if (strcmp(argv[0], "bg") == 0) {
        return builtin_bg(argc > 1 ? argv[1] : 0);
    }
    return -1;
}

static int is_builtin(const char *cmd)
{
    return strcmp(cmd, "exit") == 0 || strcmp(cmd, "help") == 0 ||
           strcmp(cmd, "echo") == 0 || strcmp(cmd, "pwd") == 0 ||
           strcmp(cmd, "cd") == 0 || strcmp(cmd, "jobs") == 0 ||
           strcmp(cmd, "fg") == 0 || strcmp(cmd, "bg") == 0;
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
    argv[argc] = 0;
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
    int w;
    do {
        w = waitpid(pid, &status);
    } while (w == -ZE_INTR);
    if (w < 0) {
        print_error("waitpid", cmd, w);
        return 127;
    }
    report_status(cmd, status);
    return status;
}

static void run_external(int argc, char **argv, int background,
                         const char *command)
{
    int pid = fork();
    if (pid < 0) {
        print_error("fork", argv[0], pid);
        return;
    }
    if (pid == 0) {
        (void)setpgid(0, 0);
        execute_command(argc, argv);
    }
    (void)setpgid(pid, pid);
    struct shell_job *job = add_job(pid, pid, 0, command, argv[0], 0);
    if (job == 0) {
        puts("sh: job table full\n");
        (void)kill(pid, ZSIGTERM);
        (void)wait_for_command(pid, argv[0]);
        return;
    }
    if (background) {
        print_job(job, "Running");
        return;
    }
    (void)tcsetpgrp(0, pid);
    int stopped = wait_job(job);
    (void)tcsetpgrp(0, shell_pgid);
    if (active_children(job) == 0) {
        job->used = 0;
    } else if (stopped) {
        print_job(job, "Stopped");
    }
}

static int run_pipeline(int left_argc, char **left_argv,
                        int right_argc, char **right_argv,
                        int background, const char *command)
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
        (void)setpgid(0, 0);
        if (dup2(fds[1], 1) < 0) {
            _exit(126);
        }
        close(fds[0]);
        close(fds[1]);
        execute_command(left_argc, left_argv);
    }
    (void)setpgid(left_pid, left_pid);

    int right_pid = fork();
    if (right_pid < 0) {
        close(fds[0]);
        close(fds[1]);
        print_error("fork", right_argv[0], right_pid);
        (void)tcsetpgrp(0, left_pid);
        (void)wait_for_command(left_pid, left_argv[0]);
        (void)tcsetpgrp(0, shell_pgid);
        return 127;
    }
    if (right_pid == 0) {
        (void)setpgid(0, left_pid);
        if (dup2(fds[0], 0) < 0) {
            _exit(126);
        }
        close(fds[0]);
        close(fds[1]);
        execute_command(right_argc, right_argv);
    }
    (void)setpgid(right_pid, left_pid);

    close(fds[0]);
    close(fds[1]);
    struct shell_job *job = add_job(left_pid, left_pid, right_pid, command,
                                    left_argv[0], right_argv[0]);
    if (job == 0) {
        puts("sh: job table full\n");
        (void)kill(-left_pid, ZSIGTERM);
        (void)wait_for_command(left_pid, left_argv[0]);
        (void)wait_for_command(right_pid, right_argv[0]);
        return 127;
    }
    if (background) {
        print_job(job, "Running");
        return 0;
    }
    (void)tcsetpgrp(0, left_pid);
    int stopped = wait_job(job);
    (void)tcsetpgrp(0, shell_pgid);
    if (active_children(job) == 0) {
        job->used = 0;
    } else if (stopped) {
        print_job(job, "Stopped");
    }
    return 0;
}

int main(void)
{
    struct zeros_sigaction sigint_action = {
        .handler = (unsigned long)on_interrupt,
        .mask = 0,
        .flags = 0,
        .restorer = 0
    };
    struct zeros_sigaction sigtstp_action = sigint_action;
    sigtstp_action.handler = (unsigned long)on_stop;
    (void)setpgid(0, 0);
    shell_pgid = getpgid(0);
    (void)sigaction(ZSIGINT, &sigint_action, 0);
    (void)sigaction(ZSIGTSTP, &sigtstp_action, 0);
    (void)tcsetpgrp(0, shell_pgid);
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
                if (n == -ZE_INTR && shell_interrupted) {
                    int sig = shell_interrupted;
                    shell_interrupted = 0;
                    puts(sig == ZSIGTSTP ? "^Z\n" : "^C\n");
                    len = 0;
                    aborted = 1;
                    break;
                }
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

        int background = 0;
        int end = len - 1;
        while (end >= 0 && (line[end] == ' ' || line[end] == '\t')) {
            end--;
        }
        if (end >= 0 && line[end] == '&') {
            background = 1;
            line[end] = '\0';
        }
        char command[LINE_MAX];
        memcpy(command, line, strlen(line) + 1);

        char *pipe_token = strchr(line, '|');
        if (pipe_token != 0) {
            if (strchr(pipe_token + 1, '|') != 0) {
                puts("sh: one pipe per command line is supported\n");
                continue;
            }
            *pipe_token = '\0';
            char *left_argv[ARGS_MAX + 1];
            char *right_argv[ARGS_MAX + 1];
            int left_argc = parse_words(line, left_argv, ARGS_MAX);
            int right_argc = parse_words(pipe_token + 1, right_argv, ARGS_MAX);
            if (left_argc <= 0 || right_argc <= 0) {
                puts("sh: expected a command on both sides of |\n");
                continue;
            }
            (void)run_pipeline(left_argc, left_argv, right_argc, right_argv,
                               background, command);
            continue;
        }

        char *argv[ARGS_MAX + 1];
        int argc = parse_words(line, argv, ARGS_MAX);
        if (argc < 0) {
            puts("sh: too many arguments\n");
            continue;
        }
        if (argc == 0) {
            continue;
        }
        if (is_builtin(argv[0]) && !background) {
            if (run_builtin(argc, argv)) {
                return 0;
            }
            continue;
        }
        run_external(argc, argv, background, command);
    }
}
