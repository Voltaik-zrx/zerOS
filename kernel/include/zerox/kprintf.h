#ifndef ZEROX_KPRINTF_H
#define ZEROX_KPRINTF_H

void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void kpanic(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));

#endif
