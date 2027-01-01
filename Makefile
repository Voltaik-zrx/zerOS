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
DISKIMG := $(BUILD)/zeros-disk.img
GPTDISKIMG := $(BUILD)/zeros-gpt-disk.img
QEMU_DISK := -drive file=$(DISKIMG),format=raw,if=ide,index=0,media=disk,snapshot=on \
	-drive file=$(GPTDISKIMG),format=raw,if=ide,index=1,media=disk,snapshot=on

CFLAGS  := -m64 -std=gnu11 -O2 -g -Wall -Wextra \
           -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
           -mno-red-zone -mno-mmx -mno-sse -mno-sse2 -mcmodel=small \
           -Ikernel/include -Iinclude -MMD -MP
LDFLAGS := -m elf_x86_64 -T linker.ld -nostdlib -z max-page-size=0x1000

C_SOURCES := \
	kernel/zerox.c \
	kernel/shell.c \
	kernel/zbash/zb_util.c \
	kernel/zbash/zb_pat.c \
	kernel/zbash/zb_parse.c \
	kernel/zbash/zb_expand.c \
	kernel/zbash/zb_exec.c \
	kernel/zbash/zb_builtins.c \
	kernel/zbash/zb_utilcmds.c \
	kernel/lib/string.c \
	kernel/lib/kprintf.c \
	kernel/drivers/console.c \
	kernel/drivers/ata.c \
	kernel/drivers/block.c \
	kernel/drivers/ramdisk.c \
	kernel/mm/pmm.c \
	kernel/mm/vmm.c \
	kernel/mm/kheap.c \
	kernel/fs/vfs.c \
	kernel/fs/fsmount.c \
	kernel/fs/zerofs.c \
	kernel/fs/zrwfs.c \
	kernel/fs/file.c \
	kernel/fs/pipe.c \
	kernel/proc/proc.c \
	kernel/proc/elf.c \
	kernel/proc/syscall.c \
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
	kernel/arch/x86_64/arch.S \
	kernel/arch/x86_64/proc_asm.S

ASM32_SOURCES := \
	kernel/arch/x86_64/boot.S

C_OBJECTS    := $(patsubst %.c,$(BUILD)/%.o,$(C_SOURCES))
ASM64_OBJECTS := $(patsubst %.S,$(BUILD)/%.o,$(ASM64_SOURCES))
ASM32_OBJECTS := $(patsubst %.S,$(BUILD)/%.o,$(ASM32_SOURCES))
USER_CFLAGS  := -m64 -std=gnu11 -O2 -g -Wall -Wextra \
                -ffreestanding -fno-builtin -fno-stack-protector \
                -fno-pic -fno-pie -mno-red-zone -mno-mmx -mno-sse -mno-sse2 \
                -mcmodel=large -fno-asynchronous-unwind-tables -Iinclude -Iuserland/include -MMD -MP
USER_LDFLAGS := -nostdlib -static -no-pie -Wl,-T,userland/user.ld \
                -Wl,--build-id=none -Wl,-z,max-page-size=0x1000
USER_PROGS   := init child sh cat ls mount systemz-init systemz systemz-recovery systemz-test
USER_ELFS    := $(patsubst %,$(BUILD)/user/%.elf,$(USER_PROGS))
USER_COMMON_OBJS := $(BUILD)/user/crt0.o $(BUILD)/user/syscall.o $(BUILD)/user/ulib.o
INITRAMFS_SRC := $(shell find initramfs -type f 2>/dev/null)
DISKFILES_SRC := $(shell find diskfiles -type f 2>/dev/null)

OBJECTS      := $(ASM32_OBJECTS) $(ASM64_OBJECTS) $(C_OBJECTS) $(BUILD)/initramfs_blob.o

.PHONY: all kernel iso recovery-iso release run run-headless test clean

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

# Freestanding userland programs staged into the Zerofs initramfs.
$(BUILD)/user/crt0.o: userland/lib/crt0.S
	@mkdir -p $(dir $@)
	$(CC) -m64 -c $< -o $@

$(BUILD)/user/syscall.o: userland/lib/syscall.c
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/ulib.o: userland/lib/ulib.c
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/%.o: userland/%.c
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/systemz-core.o: userland/systemz-core.c userland/systemz-core.h
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/%.elf: $(BUILD)/user/%.o $(USER_COMMON_OBJS) userland/user.ld
	$(CC) $(USER_LDFLAGS) -o $@ $(BUILD)/user/$*.o $(USER_COMMON_OBJS)

$(BUILD)/user/systemz-init.elf: $(BUILD)/user/systemz-init.o $(BUILD)/user/systemz-core.o $(USER_COMMON_OBJS) userland/user.ld
	$(CC) $(USER_LDFLAGS) -o $@ $(BUILD)/user/systemz-init.o $(BUILD)/user/systemz-core.o $(USER_COMMON_OBJS)

$(BUILD)/user/systemz.elf: $(BUILD)/user/systemz.o $(BUILD)/user/systemz-core.o $(USER_COMMON_OBJS) userland/user.ld
	$(CC) $(USER_LDFLAGS) -o $@ $(BUILD)/user/systemz.o $(BUILD)/user/systemz-core.o $(USER_COMMON_OBJS)

$(BUILD)/user/systemz-recovery.elf: $(BUILD)/user/systemz-recovery.o $(BUILD)/user/systemz-core.o $(USER_COMMON_OBJS) userland/user.ld
	$(CC) $(USER_LDFLAGS) -o $@ $(BUILD)/user/systemz-recovery.o $(BUILD)/user/systemz-core.o $(USER_COMMON_OBJS)

$(BUILD)/initramfs.img: $(USER_ELFS) scripts/mkzerofs.py $(INITRAMFS_SRC)
	@rm -rf $(BUILD)/initramfs-root
	@mkdir -p $(BUILD)/initramfs-root/bin
	@cp -r initramfs/. $(BUILD)/initramfs-root/
	@for prog in $(USER_PROGS); do cp $(BUILD)/user/$$prog.elf $(BUILD)/initramfs-root/bin/$$prog; done
	@cp $(BUILD)/user/systemz.elf $(BUILD)/initramfs-root/bin/systemzctl
	python3 scripts/mkzerofs.py $@ $(BUILD)/initramfs-root

$(BUILD)/initramfs_blob.c: $(BUILD)/initramfs.img scripts/embed_blob.py
	python3 scripts/embed_blob.py $@ zeros_initramfs $<

$(BUILD)/initramfs_blob.o: $(BUILD)/initramfs_blob.c
	$(CC) $(CFLAGS) -c $< -o $@

# Raw test disk: a Zerofs image wrapped in an MBR, attached as primary master.
$(BUILD)/diskfs.img: scripts/mkzerofs.py $(DISKFILES_SRC)
	@rm -rf $(BUILD)/diskfs-root
	@mkdir -p $(BUILD)/diskfs-root
	@cp -r diskfiles/. $(BUILD)/diskfs-root/
	python3 scripts/mkzerofs.py $@ $(BUILD)/diskfs-root

$(DISKIMG): $(BUILD)/diskfs.img scripts/mkdiskimg.py
	python3 scripts/mkdiskimg.py $@ $<

$(GPTDISKIMG): $(BUILD)/diskfs.img scripts/mkdiskimg.py
	python3 scripts/mkdiskimg.py $@ $< --gpt

iso: $(ISO)

recovery-iso: $(BUILD)/zeros-recovery.iso

release:
	./scripts/make-release.sh

$(BUILD)/zeros-recovery.iso: $(ISO)
	rm -rf $(BUILD)/recovery-isodir
	cp -r $(ISODIR) $(BUILD)/recovery-isodir
	sed -i 's|multiboot /boot/zerox.elf$$|multiboot /boot/zerox.elf systemz.recovery=1|' $(BUILD)/recovery-isodir/boot/grub/grub.cfg
	grub2-mkrescue -o $@ $(BUILD)/recovery-isodir >/dev/null 2>&1

$(ISO): $(KERNEL) boot/grub/grub.cfg
	@mkdir -p $(ISODIR)/boot/grub
	cp $(KERNEL) $(ISODIR)/boot/zerox.elf
	cp boot/grub/grub.cfg $(ISODIR)/boot/grub/grub.cfg
	grub2-mkrescue -o $@ $(ISODIR) >/dev/null 2>&1

run: $(ISO) $(DISKIMG) $(GPTDISKIMG)
	$(QEMU) -cdrom $(ISO) $(QEMU_DISK) -m 64M -serial stdio -display gtk

run-headless: $(ISO) $(DISKIMG) $(GPTDISKIMG)
	$(QEMU) -cdrom $(ISO) $(QEMU_DISK) -m 64M -serial stdio -monitor none -display none

test: $(ISO) $(DISKIMG) $(GPTDISKIMG)
	./scripts/test.sh

# Header dependency files emitted by -MMD (missing on a fresh tree).
-include $(C_OBJECTS:.o=.d) $(addprefix $(BUILD)/user/,$(addsuffix .d,$(USER_PROGS) syscall ulib systemz-core))

clean:
	rm -rf $(BUILD)
