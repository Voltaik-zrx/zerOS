#include <zerox/kprintf.h>
#include <zerox/console.h>
#include <zerox/io.h>
#include <zerox/types.h>

typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type)   __builtin_va_arg(ap, type)
#define va_end(ap)         __builtin_va_end(ap)

static void print_uint(uint64_t value, uint32_t base, int upper,
                       int width, char pad)
{
    char buf[32];
    int i = 0;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    if (value == 0) {
        buf[i++] = '0';
    }
    while (value != 0) {
        buf[i++] = digits[value % base];
        value /= base;
    }
    while (i < width) {
        buf[i++] = pad;
    }
    while (i > 0) {
        console_putc(buf[--i]);
    }
}

static void kvformat(const char *fmt, va_list ap)
{
    for (size_t i = 0; fmt[i] != '\0'; i++) {
        if (fmt[i] != '%') {
            console_putc(fmt[i]);
            continue;
        }
        i++;

        char pad = ' ';
        if (fmt[i] == '0') {
            pad = '0';
            i++;
        }

        int width = 0;
        while (fmt[i] >= '0' && fmt[i] <= '9') {
            width = width * 10 + (fmt[i] - '0');
            i++;
        }

        int length = 0;
        if (fmt[i] == 'l') {
            length = 1;
            i++;
            if (fmt[i] == 'l') {
                length = 2;
                i++;
            }
        } else if (fmt[i] == 'z') {
            length = 2;
            i++;
        }

        char spec = fmt[i];
        switch (spec) {
        case '%':
            console_putc('%');
            break;
        case 'c': {
            char c = (char)va_arg(ap, int);
            console_putc(c);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (s == NULL) {
                s = "(null)";
            }
            while (*s) {
                console_putc(*s++);
            }
            break;
        }
        case 'd':
        case 'i': {
            int64_t sv = (length >= 1) ? va_arg(ap, int64_t)
                                       : (int64_t)va_arg(ap, int32_t);
            if (sv < 0) {
                console_putc('-');
                print_uint((uint64_t)(-sv), 10, 0, width > 0 ? width - 1 : 0, pad);
            } else {
                print_uint((uint64_t)sv, 10, 0, width, pad);
            }
            break;
        }
        case 'u': {
            uint64_t v = (length >= 1) ? va_arg(ap, uint64_t)
                                       : (uint64_t)va_arg(ap, uint32_t);
            print_uint(v, 10, 0, width, pad);
            break;
        }
        case 'x':
        case 'X': {
            uint64_t v = (length >= 1) ? va_arg(ap, uint64_t)
                                       : (uint64_t)va_arg(ap, uint32_t);
            print_uint(v, 16, spec == 'X', width, pad);
            break;
        }
        case 'p': {
            uint64_t v = (uint64_t)(uintptr_t)va_arg(ap, void *);
            console_puts("0x");
            print_uint(v, 16, 0, 16, '0');
            break;
        }
        default:
            console_putc('%');
            if (spec != '\0') {
                console_putc(spec);
            } else {
                i--;
            }
            break;
        }
    }
}

void kprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    kvformat(fmt, ap);
    va_end(ap);
}

void kpanic(const char *fmt, ...)
{
    va_list ap;
    console_puts("\n*** KERNEL PANIC: ");
    va_start(ap, fmt);
    kvformat(fmt, ap);
    va_end(ap);
    console_puts(" ***\n");
    console_puts("System halted.\n");

    cli();
    for (;;) {
        hlt();
    }
    __builtin_unreachable();
}
