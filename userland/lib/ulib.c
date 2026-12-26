#include <zeros/unistd.h>

void *memset(void *dst, int value, unsigned long n)
{
    unsigned char *d = (unsigned char *)dst;
    for (unsigned long i = 0; i < n; i++) {
        d[i] = (unsigned char)value;
    }
    return dst;
}

void *memcpy(void *dst, const void *src, unsigned long n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    for (unsigned long i = 0; i < n; i++) {
        d[i] = s[i];
    }
    return dst;
}

void *memmove(void *dst, const void *src, unsigned long n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d < s) {
        for (unsigned long i = 0; i < n; i++) {
            d[i] = s[i];
        }
    } else if (d > s) {
        for (unsigned long i = n; i > 0; i--) {
            d[i - 1] = s[i - 1];
        }
    }
    return dst;
}

int memcmp(const void *a, const void *b, unsigned long n)
{
    const unsigned char *x = (const unsigned char *)a;
    const unsigned char *y = (const unsigned char *)b;
    for (unsigned long i = 0; i < n; i++) {
        if (x[i] != y[i]) {
            return (int)x[i] - (int)y[i];
        }
    }
    return 0;
}

unsigned long strlen(const char *s)
{
    unsigned long n = 0;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

int strcmp(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

char *strchr(const char *s, int c)
{
    while (*s != '\0') {
        if (*s == (char)c) {
            return (char *)s;
        }
        s++;
    }
    return (c == 0) ? (char *)s : 0;
}

void putchar(char c)
{
    (void)write(1, &c, 1);
}

void puts(const char *s)
{
    (void)write(1, s, strlen(s));
}

void put_int(long v)
{
    char buf[24];
    int pos = 0;
    if (v < 0) {
        putchar('-');
        unsigned long u = (unsigned long)(-(v + 1)) + 1UL;
        v = (long)u;
    }
    unsigned long u = (unsigned long)v;
    if (u == 0) {
        putchar('0');
        return;
    }
    while (u > 0 && pos < (int)sizeof(buf)) {
        buf[pos++] = (char)('0' + (u % 10));
        u /= 10;
    }
    while (pos > 0) {
        putchar(buf[--pos]);
    }
}

void put_hex(unsigned long v)
{
    static const char digits[] = "0123456789abcdef";
    char buf[16];
    for (int i = 15; i >= 0; i--) {
        buf[i] = digits[v & 0xF];
        v >>= 4;
    }
    puts("0x");
    for (int i = 0; i < 16; i++) {
        putchar(buf[i]);
    }
}
