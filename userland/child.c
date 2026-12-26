#include <zeros/unistd.h>

int main(void)
{
    puts("child: exec ok pid=");
    put_int(getpid());
    puts(" ppid=");
    put_int(getppid());
    puts("\n");
    return 7;
}
