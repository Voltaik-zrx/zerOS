#include <zerox/serial.h>
#include <zerox/io.h>

#define COM1_PORT 0x3F8

void serial_init(void)
{
    outb(COM1_PORT + 1, 0x00); /* disable interrupts */
    outb(COM1_PORT + 3, 0x80); /* enable DLAB */
    outb(COM1_PORT + 0, 0x03); /* divisor low: 38400 baud */
    outb(COM1_PORT + 1, 0x00); /* divisor high */
    outb(COM1_PORT + 3, 0x03); /* 8N1 */
    outb(COM1_PORT + 2, 0xC7); /* enable + clear FIFOs */
    outb(COM1_PORT + 4, 0x0B); /* DTR, RTS, OUT2 */
}

static int serial_tx_ready(void)
{
    return (inb(COM1_PORT + 5) & 0x20) != 0;
}

void serial_putc(char c)
{
    while (!serial_tx_ready()) {
        /* wait for the UART to drain */
    }
    outb(COM1_PORT, (uint8_t)c);
}

void serial_puts(const char *s)
{
    while (*s) {
        serial_putc(*s++);
    }
}

int serial_getchar(void)
{
    if ((inb(COM1_PORT + 5) & 0x01) == 0) {
        return -1;
    }
    return (int)inb(COM1_PORT);
}
