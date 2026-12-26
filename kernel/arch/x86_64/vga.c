#include <zerox/vga.h>
#include <zerox/io.h>

#define VGA_WIDTH  80
#define VGA_HEIGHT 25
#define VGA_MEMORY ((volatile uint16_t *)0xB8000)

static int cursor_row;
static int cursor_col;
static uint8_t current_attr = 0x07; /* light grey on black */

static uint16_t vga_cell(char c)
{
    return (uint16_t)((uint8_t)c | ((uint16_t)current_attr << 8));
}

static void vga_update_cursor(void)
{
    uint16_t pos = (uint16_t)(cursor_row * VGA_WIDTH + cursor_col);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

static void vga_scroll(void)
{
    for (int row = 1; row < VGA_HEIGHT; row++) {
        for (int col = 0; col < VGA_WIDTH; col++) {
            VGA_MEMORY[(row - 1) * VGA_WIDTH + col] =
                VGA_MEMORY[row * VGA_WIDTH + col];
        }
    }
    for (int col = 0; col < VGA_WIDTH; col++) {
        VGA_MEMORY[(VGA_HEIGHT - 1) * VGA_WIDTH + col] = vga_cell(' ');
    }
    cursor_row = VGA_HEIGHT - 1;
}

void vga_clear(void)
{
    for (int i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++) {
        VGA_MEMORY[i] = vga_cell(' ');
    }
    cursor_row = 0;
    cursor_col = 0;
    vga_update_cursor();
}

void vga_set_color(uint8_t attr)
{
    current_attr = attr;
}

void vga_init(void)
{
    current_attr = 0x07;
    vga_clear();
}

void vga_putc(char c)
{
    switch (c) {
    case '\n':
        cursor_col = 0;
        cursor_row++;
        break;
    case '\r':
        cursor_col = 0;
        break;
    case '\b':
        if (cursor_col > 0) {
            cursor_col--;
        }
        break;
    case '\t':
        do {
            VGA_MEMORY[cursor_row * VGA_WIDTH + cursor_col] = vga_cell(' ');
            cursor_col++;
            if (cursor_col >= VGA_WIDTH) {
                cursor_col = 0;
                cursor_row++;
                if (cursor_row >= VGA_HEIGHT) {
                    vga_scroll();
                }
            }
        } while (cursor_col % 8 != 0);
        break;
    default:
        VGA_MEMORY[cursor_row * VGA_WIDTH + cursor_col] = vga_cell(c);
        cursor_col++;
        if (cursor_col >= VGA_WIDTH) {
            cursor_col = 0;
            cursor_row++;
        }
        break;
    }

    if (cursor_row >= VGA_HEIGHT) {
        vga_scroll();
    }
    vga_update_cursor();
}

void vga_puts(const char *s)
{
    while (*s) {
        vga_putc(*s++);
    }
}
