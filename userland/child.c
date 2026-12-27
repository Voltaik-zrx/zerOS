#include <zeros/unistd.h>

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "cloexec") == 0) {
        char c;
        if (read(3, &c, 1) != -ZE_BADF) {
            return 8;
        }
        puts("child: close-on-exec ok\n");
        return 0;
    }
    puts("child: exec ok pid=");
    put_int(getpid());
    puts(" ppid=");
    put_int(getppid());
    puts("\n");
    return 7;
}
