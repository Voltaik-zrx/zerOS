#include <zeros/unistd.h>

static int parse_number(const char *text, int *value)
{
    if (text == 0 || *text == '\0' || value == 0) {
        return -1;
    }
    int result = 0;
    while (*text != '\0') {
        if (*text < '0' || *text > '9') {
            return -1;
        }
        int digit = *text++ - '0';
        if (result > (2147483647 - digit) / 10) {
            return -1;
        }
        result = result * 10 + digit;
    }
    *value = result;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        puts("usage: mount DRIVE PARTITION MOUNTPOINT\n");
        return 2;
    }
    int drive = 0;
    int partition = 0;
    if (parse_number(argv[1], &drive) != 0 ||
        parse_number(argv[2], &partition) != 0) {
        puts("mount: drive and partition must be decimal numbers\n");
        return 2;
    }
    int rc = mount(drive, partition, argv[3]);
    if (rc != 0) {
        puts("mount: failed with error ");
        put_int(rc);
        putchar('\n');
        return 1;
    }
    puts("mounted ");
    puts(argv[3]);
    putchar('\n');
    return 0;
}
