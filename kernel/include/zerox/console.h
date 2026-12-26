#ifndef ZEROX_CONSOLE_H
#define ZEROX_CONSOLE_H

#include <zerox/types.h>

void console_init(void);
void console_putc(char c);
void console_puts(const char *s);
void console_clear(void);
void console_set_color(uint8_t attr);

#endif
