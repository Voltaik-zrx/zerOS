#ifndef ZEROX_CONSOLE_H
#define ZEROX_CONSOLE_H

#include <zerox/types.h>

typedef void (*console_sink_fn)(void *user, char c);

void console_init(void);
void console_putc(char c);
void console_push_sink(console_sink_fn fn, void *user);
void console_pop_sink(void);
void console_push_err_sink(console_sink_fn fn, void *user);
void console_pop_err_sink(void);
void console_dup_out_to_err(void);
void console_puts(const char *s);
void console_puterrc(char c);
void console_puterrs(const char *s);
void console_clear(void);
void console_set_color(uint8_t attr);

#endif
