#!/usr/bin/env bash
# zbash end-to-end serial test: drives the Bash-like shell inside ZerOS.
set -euo pipefail

cd "$(dirname "$0")/.."

ISO="build/zeros.iso"
OUT="build/test-bash-output.log"
NORM="build/test-bash-output.norm"

if [ ! -f "$ISO" ]; then
    make iso
fi

(
    sleep 0.8
    printf '%s\n' 'x=5; echo ans=$((x*2+1)) ${undef:-fallback}'
    sleep 0.15
    printf '%s\n' 'if [ $x -gt 3 ]; then echo gt-$x-ok; else echo no; fi'
    sleep 0.15
    printf '%s\n' 'for i in alpha beta gamma; do echo $i; done | tr a-z A-Z'
    sleep 0.20
    printf '%s\n' 's=0; i=1; while [ $i -le 5 ]; do s=$((s+i)); i=$((i+1)); done; echo sum=$s'
    sleep 0.20
    printf '%s\n' 'f() { local x=$1; echo f-$x-$#; return 7; }; f hi; echo rc=$?'
    sleep 0.20
    printf '%s\n' 'echo one > ram.txt; echo two >> ram.txt; echo lines=$(wc -l < ram.txt)'
    sleep 0.20
    printf '%s\n' 'printf "%s:%03d\n" z 7'
    sleep 0.15
    printf '%s\n' "printf 'aa\nbb\ncc\n' | grep -v bb | tr a-z A-Z"
    sleep 0.20
    printf '%s\n' "echo 'sourced=ok' > lib.sh; source lib.sh; echo src=\$sourced"
    sleep 0.20
    printf '%s\n' 'echo "sub=$(echo hi | tr a-z A-Z)"'
    sleep 0.20
    # Multiline compound command: continuation prompt and accumulated input.
    printf '%s\n' 'if true; then'
    sleep 0.25
    printf '%s\n' 'echo multi-$((2+3))'
    sleep 0.20
    printf 'fi\n'
    sleep 0.20
    # Backslash-newline continuation across two lines.
    printf '%s\n' 'echo joined-\'
    sleep 0.25
    printf 'part\n'
    sleep 0.20
    # Syntax error must not kill the shell.
    printf 'fi\n'
    sleep 0.15
    printf '%s\n' 'echo alive-after-error'
    sleep 0.20
    printf 'reboot\n'
) | timeout 25 qemu-system-x86_64 -cdrom "$ISO" -m 64M -serial stdio \
      -monitor none -display none -no-reboot >"$OUT" 2>&1 || true

tr -d '\r' < "$OUT" > "$NORM"

echo "--- zbash serial checks ---"
check() {
    if grep -qF "$1" "$NORM"; then
        echo "ok   : $1"
    else
        echo "FAIL : $1"
        exit 1
    fi
}

check_line() {
    if grep -qxF "$1" "$NORM"; then
        echo "ok   : line '$1'"
    else
        echo "FAIL : missing exact output line '$1'"
        exit 1
    fi
}

check "ans=11 fallback"
check "gt-5-ok"
check_line "ALPHA"
check_line "BETA"
check_line "GAMMA"
check "sum=15"
check "f-hi-1"
check "rc=7"
check "lines=2"
check_line "z:007"
check_line "AA"
check_line "CC"
check "src=ok"
check "sub=HI"
check_line "multi-5"
check_line "joined-part"
check "> echo multi-"
check "zbash: unexpected reserved word"
check_line "alive-after-error"
check "rebooting..."

echo "BASH CHECKS PASSED"
