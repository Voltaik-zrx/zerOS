#include <zerox/console.h>
#include <zerox/vga.h>
#include <zerox/serial.h>

#define CONSOLE_MAX_SINKS 16

struct console_sink {
    console_sink_fn fn;
    void *user;
};

static struct console_sink sinks[CONSOLE_MAX_SINKS];
static int sink_depth;

void console_init(void)
{
    serial_init();
    vga_init();
}

void console_push_sink(console_sink_fn fn, void *user)
{
    if (sink_depth >= CONSOLE_MAX_SINKS || fn == NULL) {
        return;
    }
    sinks[sink_depth].fn = fn;
    sinks[sink_depth].user = user;
    sink_depth++;
}

void console_pop_sink(void)
{
    if (sink_depth > 0) {
        sink_depth--;
    }
}

void console_putc(char c)
{
    if (sink_depth > 0) {
        sinks[sink_depth - 1].fn(sinks[sink_depth - 1].user, c);
        return;
    }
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
    /* ANSI clear screen + home for serial/terminal emulators. */
    serial_puts("\x1b[2J\x1b[H");
}

void console_set_color(uint8_t attr)
{
    vga_set_color(attr);
}
