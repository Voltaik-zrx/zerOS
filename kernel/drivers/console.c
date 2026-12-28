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
static struct console_sink err_sinks[CONSOLE_MAX_SINKS];
static int err_sink_depth;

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

void console_push_err_sink(console_sink_fn fn, void *user)
{
    if (err_sink_depth >= CONSOLE_MAX_SINKS) return;
    err_sinks[err_sink_depth].fn = fn;
    err_sinks[err_sink_depth].user = user;
    err_sink_depth++;
}

void console_pop_err_sink(void)
{
    if (err_sink_depth > 0) err_sink_depth--;
}

void console_dup_out_to_err(void)
{
    if (err_sink_depth >= CONSOLE_MAX_SINKS) return;
    if (sink_depth > 0) {
        err_sinks[err_sink_depth] = sinks[sink_depth - 1];
    } else {
        err_sinks[err_sink_depth].fn = NULL;
        err_sinks[err_sink_depth].user = NULL;
    }
    err_sink_depth++;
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

void console_puterrc(char c)
{
    if (err_sink_depth > 0 && err_sinks[err_sink_depth - 1].fn != NULL) {
        err_sinks[err_sink_depth - 1].fn(err_sinks[err_sink_depth - 1].user, c);
        return;
    }
    vga_putc(c);
    if (c == '\n') serial_putc('\r');
    serial_putc(c);
}

void console_puterrs(const char *s)
{
    while (*s) console_puterrc(*s++);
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
