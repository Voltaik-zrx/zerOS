#include <zerox/keyboard.h>
#include <zerox/idt.h>
#include <zerox/pic.h>
#include <zerox/io.h>

#define KBD_DATA_PORT 0x60
#define KBD_BUF_SIZE  256

static volatile char kbd_buf[KBD_BUF_SIZE];
static volatile uint16_t kbd_head;
static volatile uint16_t kbd_tail;
static int shift_down;

/* US QWERTY, scancode set 1 (make codes). */
static const char keymap[128] = {
    0,   27,  '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t','q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0,   'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    0,   '\\','z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,
    '*', 0,   ' '
};

static const char keymap_shift[128] = {
    0,   27,  '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t','Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0,   'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',
    0,   '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,
    '*', 0,   ' '
};

static void kbd_push(char c)
{
    uint16_t next = (uint16_t)((kbd_head + 1) % KBD_BUF_SIZE);
    if (next != kbd_tail) {
        kbd_buf[kbd_head] = c;
        kbd_head = next;
    }
}

static void keyboard_irq(struct regs *r)
{
    UNUSED(r);
    uint8_t scancode = inb(KBD_DATA_PORT);
    static int e0_prefix;

    if (scancode == 0xE0) {
        e0_prefix = 1;
        return;
    }
    if (e0_prefix) {
        e0_prefix = 0;
        return;
    }

    if (scancode == 0x2A || scancode == 0x36) {
        shift_down = 1;
        return;
    }
    if (scancode == 0xAA || scancode == 0xB6) {
        shift_down = 0;
        return;
    }
    if (scancode & 0x80) {
        return; /* key release */
    }

    char c = shift_down ? keymap_shift[scancode] : keymap[scancode];
    if (c != 0) {
        kbd_push(c);
    }
}

void keyboard_init(void)
{
    kbd_head = 0;
    kbd_tail = 0;
    shift_down = 0;

    while (inb(0x64) & 0x01) {
        (void)inb(KBD_DATA_PORT);
    }

    irq_register(1, keyboard_irq);
    pic_unmask(1);
}

int keyboard_getchar(void)
{
    if (kbd_tail == kbd_head) {
        return -1;
    }
    char c = kbd_buf[kbd_tail];
    kbd_tail = (uint16_t)((kbd_tail + 1) % KBD_BUF_SIZE);
    return (unsigned char)c;
}
