#!/usr/bin/env bash
# Smoke test: boot the ISO headless, drive the serial console, check key output.
set -euo pipefail

cd "$(dirname "$0")/.."

ISO="build/zeros.iso"
DISK="build/zeros-disk.img"
GPTDISK="build/zeros-gpt-disk.img"
OUT="build/test-output.log"
mkdir -p build

if [ ! -f "$ISO" ] || [ ! -f "$DISK" ]; then
    make iso
fi

DISK_ARGS=(-drive "file=$DISK,format=raw,if=ide,index=0,media=disk,snapshot=on"
           -drive "file=$GPTDISK,format=raw,if=ide,index=1,media=disk,snapshot=on"
           -boot order=d)

# Give the kernel and SystemZ init time to finish booting before commands.
(
    sleep 1.0
    printf 'help\n'
    sleep 0.1
    printf 'version\n'
    sleep 0.1
    printf 'info\n'
    sleep 0.1
    printf 'mem\n'
    sleep 0.1
    printf 'memtest\n'
    sleep 0.1
    printf 'vmmtest\n'
    sleep 0.2
    printf 'zerofstest\n'
    sleep 0.1
    printf 'proctest\n'
    sleep 0.3
    printf 'disk\n'
    sleep 0.2
    printf 'disktest\n'
    sleep 0.3
    printf 'init\n'
    sleep 2.5
    printf 'run sh\n'
    sleep 0.4
    printf 'mount 0 2 /disk3\n'
    sleep 0.3
    printf 'cat /disk3/readme.txt\n'
    sleep 0.2
    printf 'mount 1 1 /gpt\n'
    sleep 0.3
    printf 'cat /gpt/readme.txt\n'
    sleep 0.2
    printf 'echo pipeline-ok | cat\n'
    sleep 0.5
    printf 'cat /etc/motd | child\n'
    sleep 0.5
    for n in 1 2 3 4 5 6 7 8; do
        printf 'echo pipeline-cleanup | cat\n'
        sleep 0.12
    done
    printf 'ls /bin\n'
    sleep 0.2
    printf 'cat /etc/motd\n'
    sleep 0.2
    printf 'ls /disk\n'
    sleep 0.2
    printf 'cat /disk/readme.txt\n'
    sleep 0.2
    printf 'cd /disk/data\n'
    sleep 0.2
    printf 'cat merhaba.txt\n'
    sleep 0.2
    printf 'cd /\n'
    sleep 0.2
    printf 'pwd\n'
    sleep 0.2
    printf 'cd /etc\n'
    sleep 0.2
    printf 'cat version\n'
    sleep 0.2
    printf 'help\n'
    sleep 0.2
    printf 'echo discarded'
    sleep 0.2
    printf '\003'
    sleep 0.2
    printf 'echo after-line-ctrl-c\n'
    sleep 0.3
    printf 'cat\n'
    sleep 0.4
    printf '\003'
    sleep 0.4
    printf 'echo after-ctrl-c\n'
    sleep 0.3
    printf 'cat\n'
    sleep 0.4
    printf '\032'
    sleep 0.4
    printf 'jobs\n'
    sleep 0.3
    printf 'bg\n'
    sleep 0.3
    printf 'jobs\n'
    sleep 0.3
    printf 'fg\n'
    sleep 0.4
    printf '\003'
    sleep 0.4
    printf 'echo after-job-control\n'
    sleep 0.3
    printf 'cat | cat\n'
    sleep 0.4
    printf '\032'
    sleep 0.4
    printf 'jobs\n'
    sleep 0.3
    printf 'fg\n'
    sleep 0.4
    printf '\003'
    sleep 0.4
    printf 'echo after-pipeline-job-control\n'
    sleep 0.3
    printf 'echo background-ok &\n'
    sleep 0.3
    printf 'exit\n'
    sleep 0.4
    printf 'ps\n'
    sleep 0.2
    printf 'echo ZerOS serial shell works\n'
    sleep 0.1
    printf 'uptime\n'
    sleep 0.1
    printf 'boguscmd\n'
    sleep 0.1
    printf 'reboot\n'
) | timeout 20 qemu-system-x86_64 -cdrom "$ISO" "${DISK_ARGS[@]}" -m 64M -serial stdio -monitor none -display none -no-reboot >"$OUT" 2>&1 || true

cat "$OUT"

echo "--- checks ---"
check() {
    if grep -qF "$1" "$OUT"; then
        echo "ok   : $1"
    else
        echo "FAIL : $1"
        exit 1
    fi
}

check_regex() {
    if grep -qE "$1" "$OUT"; then
        echo "ok   : /$1/"
    else
        echo "FAIL : /$1/"
        exit 1
    fi
}

check "ZerOS / Zerox kernel 0.1.0-alpha"
check "(x86_64, 64-bit long mode)"
check "usable detected"
check "pages tracked"
check "65020 KiB"
check "paging: 4-level x86_64"
check "vmm: dynamic 4 KiB mappings ready"
check "NX=on"
check "heap: 0x"
check "[vfs] Zerofs initramfs:"
check "[ata] primary master: \"QEMU HARDDISK\""
check "[vfs] mounted disk Zerofs at /disk"
check "interrupts enabled"
check "zerox> help"
check "Zerox kernel shell commands:"
check "ZerOS 0.1.0-alpha / Zerox 0.1.0-alpha"
check "x86_64 (64-bit long mode)"
check "memtest: PASS"
check "vmmtest: PASS"
check "zerofstest: PASS"
check "proctest: PASS"
check "[ata] PCI IDE bus-master DMA at I/O 0x"
check "[block] 3 devices: ram0 (128 sectors) ata0 (384 sectors) ata1 (384 sectors)"
check "[block] ram0 sector read/write self-test ok"
check "disktest: PASS (ATA DMA write/read/flush"
check "part1: type=0x83 start=1 sectors=127"
check "part2: type=0x83 start=128 sectors=127"
check "ata1: ATA \"QEMU HARDDISK\""
check "disk: Zerofs partition mounted at /disk"
check "address space clone"
check "user: started systemz-init as pid 1"
check "user: started init as pid "
check "init: hello from ring 3, pid="
check "init: user pointer check ok"
check "init: brk ok"
check "init: mmap ok"
check "init: vfs read/stat/lseek/getdents ok"
check "[vfs] /dev/null, /dev/zero and /dev/ram0 devices ready"
check "init: /dev/zero read ok"
check "init: /dev/ram0 RAM disk ok"
check "init: cwd and relative paths ok"
check "init: disk fs ok"
check "init: fork shares file offsets ok"
check "init: dup/dup2/fcntl ok"
check "init: close-on-exec ok"
check "child: close-on-exec ok"
check "init: pipe fork/dup/blocking read/EOF ok"
check "init: pipe bounded buffer/backpressure/EPIPE/close-wakeup ok"
check "init: fork+wait ok status=42"
check "child: exec ok pid="
check "init: exec child ok status=7"
check "init: execve argv + vfs cat ok"
check "init: execve max argv ok"
check "init: sleep ok"
check "init: worker A"
check "init: worker B"
check "init: scheduler preemption ok"
check "init: address space isolation ok"
check "init: kernel page protection ok"
check "init: process group/session setup ok"
check "init: process-group signal/terminal owner ok"
check "init: writable ramfs rename and fd safety ok"
check "init: second MBR partition mount and validation ok"
check "init: GPT partition and CRC validation ok"
check "[vfs] mounted ZRWFS at /persist"
check "init: writable ZRWFS single-writer guard ok"
check "init: writable ZRWFS rename/unlink and fd safety ok"
check "init: stop/continue waitpid semantics ok"
check "init: signal disposition/delivery/return/wakeup ok"
check "[user] page fault addr=0x0000000000100000 (protection, read, user)"
check "init: ALL TESTS PASSED"
check_regex '^user: pid [0-9]+ exited with status 0' 
check "user: started sh as pid "
check "sh: ZerOS user shell (type 'help' for commands)"
check "mounted /disk3"
check "zsh> cat /disk3/readme.txt"
check "ZerOS disk fs ready"
check "mounted /gpt"
check "zsh> cat /gpt/readme.txt"
check "zsh> echo pipeline-ok | cat"
check "pipeline-ok"
check "zsh> cat /etc/motd | child"
check "sh: child exited with status 7"
if [ "$(tr -d '\r' < "$OUT" | grep -c '^pipeline-cleanup$')" -ne 8 ]; then
    echo "FAIL : pipeline descriptor cleanup/reuse"
    exit 1
else
    echo "ok   : pipeline descriptor cleanup/reuse"
fi
check "zsh> ls /bin"
check "zsh> cat /etc/motd"
check "zsh> ls /disk"
check "zsh> cat /disk/readme.txt"
check "ZerOS disk fs ready"
check "zsh> cd /disk/data"
check "zsh> cat merhaba.txt"
check "Merhaba disk dosya sistemi!"
check "zsh> cd /"
check "zsh> pwd"
check "zsh> cd /etc"
check "zsh> cat version"
check "ZerOS userland initramfs ready"
check "sh: builtins: cd [DIR], pwd, echo ARGS..., help, exit"
check "after-line-ctrl-c"
check "sh: cat exited with status 130"
check "after-ctrl-c"
check "Stopped cat"
check "Running cat"
check "after-job-control"
check "cat | cat"
check "after-pipeline-job-control"
check "Running echo background-ok"
check "background-ok"
check "sh: bye"
check "pid=0 ppid=0 state=cur name=kshell *"
if grep -q "state=zmb" "$OUT"; then
    echo "FAIL : no orphan zombies after init"
    exit 1
else
    echo "ok   : no orphan zombies after init"
fi
check "ZerOS serial shell works"
check "zbash: boguscmd: command not found"
check "zbash (Bash-compatible scripting shell):"
check "rebooting..."

echo "--- SystemZ boot, control and logging ---"
./scripts/test-systemz.sh

echo "--- keyboard (PS/2 via QEMU sendkey) ---"
python3 scripts/test-keyboard.py

echo "--- zbash language ---"
./scripts/test-bash.sh

echo "ALL CHECKS PASSED"
