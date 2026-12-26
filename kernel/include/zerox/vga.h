#ifndef ZEROX_VGA_H
#define ZEROX_VGA_H

#include <zerox/types.h>

void vga_init(void);
void vga_clear(void);
void vga_set_color(uint8_t attr);
void vga_putc(char c);
void vga_puts(const char *s);

#endif
