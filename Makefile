# ZerOS - Zerox kernel (x86_64) build system

CC      := gcc
LD      := ld
AS32    := gcc
OBJCOPY := objcopy
QEMU    := qemu-system-x86_64

BUILD   := build
ISODIR  := $(BUILD)/isodir
KERNEL  := $(BUILD)/zerox.elf
ISO     := $(BUILD)/zeros.iso

CFLAGS  := -m64 -std=gnu11 -O2 -g -Wall -Wextra \
           -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
           -mno-red-zone -mno-mmx -mno-sse -mno-sse2 -mcmodel=small \
           -Ikernel/include
LDFLAGS := -m elf_x86_64 -T linker.ld -nostdlib -z max-page-size=0x1000

C_SOURCES := \
	kernel/zerox.c \
	kernel/shell.c \
	kernel/zbash/zb_util.c \
	kernel/zbash/zb_parse.c \
	kernel/zbash/zb_expand.c \
	kernel/zbash/zb_exec.c \
	kernel/zbash/zb_builtins.c \
	kernel/zbash/zb_utilcmds.c \
	kernel/lib/string.c \
	kernel/lib/kprintf.c \
	kernel/drivers/console.c \
	kernel/mm/pmm.c \
	kernel/mm/vmm.c \
	kernel/mm/kheap.c \
	kernel/arch/x86_64/gdt.c \
	kernel/arch/x86_64/idt.c \
	kernel/arch/x86_64/pic.c \
	kernel/arch/x86_64/timer.c \
	kernel/arch/x86_64/keyboard.c \
	kernel/arch/x86_64/serial.c \
	kernel/arch/x86_64/vga.c \
	kernel/arch/x86_64/paging.c

ASM64_SOURCES := \
	kernel/arch/x86_64/isr_stubs.S \
	kernel/arch/x86_64/arch.S

ASM32_SOURCES := \
	kernel/arch/x86_64/boot.S

C_OBJECTS    := $(patsubst %.c,$(BUILD)/%.o,$(C_SOURCES))
ASM64_OBJECTS := $(patsubst %.S,$(BUILD)/%.o,$(ASM64_SOURCES))
ASM32_OBJECTS := $(patsubst %.S,$(BUILD)/%.o,$(ASM32_SOURCES))
OBJECTS      := $(ASM32_OBJECTS) $(ASM64_OBJECTS) $(C_OBJECTS)

.PHONY: all kernel iso run run-headless test clean

all: iso

kernel: $(KERNEL)

$(KERNEL): $(OBJECTS) linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -o $@ $(OBJECTS)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# boot.S contains both the 32-bit Multiboot entry and the 64-bit long-mode entry.
$(BUILD)/kernel/arch/x86_64/boot.o: kernel/arch/x86_64/boot.S
	@mkdir -p $(dir $@)
	$(CC) -m64 -c $< -o $@

$(BUILD)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) -m64 -c $< -o $@

iso: $(ISO)

$(ISO): $(KERNEL) boot/grub/grub.cfg
	@mkdir -p $(ISODIR)/boot/grub
	cp $(KERNEL) $(ISODIR)/boot/zerox.elf
	cp boot/grub/grub.cfg $(ISODIR)/boot/grub/grub.cfg
	grub2-mkrescue -o $@ $(ISODIR) >/dev/null 2>&1

run: $(ISO)
	$(QEMU) -cdrom $(ISO) -m 64M -serial stdio -display gtk

run-headless: $(ISO)
	$(QEMU) -cdrom $(ISO) -m 64M -serial stdio -monitor none -display none

test: $(ISO)
	./scripts/test.sh

clean:
	rm -rf $(BUILD)
