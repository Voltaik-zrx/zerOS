#include <zeros/unistd.h>

int main(int argc, char **argv)
{
    if (argc < 2) {
        puts("cat: usage: cat FILE...\n");
        return 1;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], ZO_RDONLY);
        if (fd < 0) {
            puts("cat: ");
            puts(argv[i]);
            puts(": error ");
            put_int(fd);
            puts("\n");
            status = 1;
            continue;
        }
        char buf[512];
        for (;;) {
            long n = read(fd, buf, sizeof(buf));
            if (n < 0) {
                puts("cat: ");
                puts(argv[i]);
                puts(": read error ");
                put_int(n);
                puts("\n");
                status = 1;
                break;
            }
            if (n == 0) {
                break;
            }
            long off = 0;
            while (off < n) {
                long w = write(1, buf + off, (unsigned long)(n - off));
                if (w <= 0) {
                    status = 1;
                    off = n;
                    break;
                }
                off += w;
            }
        }
        close(fd);
    }
    return status;
}
