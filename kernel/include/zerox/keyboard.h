#ifndef ZEROX_KEYBOARD_H
#define ZEROX_KEYBOARD_H

void keyboard_init(void);
int keyboard_getchar(void); /* non-blocking; -1 when buffer is empty */

#endif
