#include <zeros/unistd.h>

int main(int argc, char **argv)
{
    const char *path = (argc > 1) ? argv[1] : ".";
    int fd = open(path, ZO_RDONLY);
    if (fd < 0) {
        puts("ls: ");
        puts(path);
        puts(": error ");
        put_int(fd);
        puts("\n");
        return 1;
    }
    struct zeros_dirent ents[8];
    int status = 0;
    for (;;) {
        long n = getdents(fd, ents, sizeof(ents));
        if (n < 0) {
            puts("ls: getdents error ");
            put_int(n);
            puts("\n");
            status = 1;
            break;
        }
        if (n == 0) {
            break;
        }
        long count = n / (long)sizeof(ents[0]);
        for (long i = 0; i < count; i++) {
            putchar(ents[i].type == ZDT_DIR ? 'd' : '-');
            putchar(' ');
            puts(ents[i].name);
            putchar('\n');
        }
    }
    close(fd);
    return status;
}
