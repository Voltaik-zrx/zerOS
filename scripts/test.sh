#!/usr/bin/env bash
# Smoke test: boot the ISO headless, drive the serial console, check key output.
set -euo pipefail

cd "$(dirname "$0")/.."

ISO="build/zeros.iso"
OUT="build/test-output.log"
mkdir -p build

if [ ! -f "$ISO" ]; then
    make iso
fi

# Give the timer a moment before running the commands.
(
    sleep 0.6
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
    sleep 0.3
    printf 'init\n'
    sleep 2.5
    printf 'run sh\n'
    sleep 0.4
    printf 'ls /bin\n'
    sleep 0.2
    printf 'cat /etc/motd\n'
    sleep 0.2
    printf 'pwd\n'
    sleep 0.2
    printf 'cd /etc\n'
    sleep 0.2
    printf 'cat version\n'
    sleep 0.2
    printf 'help\n'
    sleep 0.2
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
) | timeout 20 qemu-system-x86_64 -cdrom "$ISO" -m 64M -serial stdio -monitor none -display none -no-reboot >"$OUT" 2>&1 || true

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

check "ZerOS / Zerox kernel 0.1.0"
check "(x86_64, 64-bit long mode)"
check "usable detected"
check "pages tracked"
check "65020 KiB"
check "paging: 4-level x86_64"
check "vmm: dynamic 4 KiB mappings ready"
check "NX=on"
check "heap: 0x"
check "[vfs] Zerofs initramfs:"
check "interrupts enabled"
check "zerox> help"
check "Zerox kernel shell commands:"
check "ZerOS 0.1.0 / Zerox 0.1.0"
check "x86_64 (64-bit long mode)"
check "memtest: PASS"
check "vmmtest: PASS"
check "address space clone"
check "user: started init as pid 1"
check "init: hello from ring 3, pid=1 ppid=0"
check "init: user pointer check ok"
check "init: brk ok"
check "init: mmap ok"
check "init: vfs read/stat/lseek/getdents ok"
check "init: cwd and relative paths ok"
check "init: fork shares file offsets ok"
check "init: fork+wait ok status=42"
check "child: exec ok pid="
check "init: exec child ok status=7"
check "init: execve argv + vfs cat ok"
check "init: sleep ok"
check "init: worker A"
check "init: worker B"
check "init: scheduler preemption ok"
check "init: address space isolation ok"
check "init: kernel page protection ok"
check "[user] page fault addr=0x0000000000100000 (protection, read, user)"
check "init: ALL TESTS PASSED"
check "user: pid 1 exited with status 0"
check "user: started sh as pid "
check "sh: ZerOS user shell (type 'help' for commands)"
check "zsh> ls /bin"
check "zsh> cat /etc/motd"
check "zsh> pwd"
check "zsh> cd /etc"
check "zsh> cat version"
check "ZerOS userland initramfs ready"
check "sh: builtins: cd [DIR], pwd, echo ARGS..., help, exit"
check "zsh> exit"
check "sh: bye"
check "pid=0 ppid=0 state=cur name=kshell *"
check "ZerOS serial shell works"
check "zbash: boguscmd: command not found"
check "zbash (Bash-compatible scripting shell):"
check "rebooting..."

echo "--- keyboard (PS/2 via QEMU sendkey) ---"
python3 scripts/test-keyboard.py

echo "--- zbash language ---"
./scripts/test-bash.sh

echo "ALL CHECKS PASSED"
