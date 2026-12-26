#include <zerox/console.h>
#include <zerox/vga.h>
#include <zerox/serial.h>

void console_init(void)
{
    serial_init();
    vga_init();
}

void console_putc(char c)
{
    vga_putc(c);
    if (c == '\n') {
        serial_putc('\r');
    }
    serial_putc(c);
}

void console_puts(const char *s)
{
    while (*s) {
        console_putc(*s++);
    }
}

void console_clear(void)
{
    vga_clear();
}

void console_set_color(uint8_t attr)
{
    vga_set_color(attr);
}
