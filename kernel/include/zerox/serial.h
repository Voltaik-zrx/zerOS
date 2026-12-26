#ifndef ZEROX_SERIAL_H
#define ZEROX_SERIAL_H

void serial_init(void);
void serial_putc(char c);
void serial_puts(const char *s);
int serial_getchar(void); /* non-blocking; -1 when no byte is available */

#endif
