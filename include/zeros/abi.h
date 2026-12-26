#ifndef ZEROS_ABI_H
#define ZEROS_ABI_H

/* User virtual layout (PML4 slots 1..255 are private per address space). */
#define ZEROS_USER_BASE        0x0000008000000000ULL
#define ZEROS_USER_STACK_TOP   0x0000008001000000ULL
#define ZEROS_USER_STACK_PAGES 16UL
#define ZEROS_USER_MMAP_BASE   0x0000008010000000ULL
#define ZEROS_USER_TOP         0x0000800000000000ULL

/* Ring-3 selectors and initial flags. */
#define ZEROS_USER_CS      0x23
#define ZEROS_USER_DS      0x1B
#define ZEROS_USER_RFLAGS  0x202

#endif
