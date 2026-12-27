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
    # Bash pattern matching: case with glob patterns and alternatives.
    printf '%s\n' 'x=abcabc; case $x in a*) echo case-star-ok;; *) echo case-bad;; esac'
    sleep 0.15
    printf '%s\n' 'n=7; case $n in [0-9]) echo case-class-ok;; esac; case $n in x|7) echo case-alt-ok;; esac'
    sleep 0.15
    printf '%s\n' 'p="*"; case abc in $p) echo pat-unquoted-ok;; esac; case abc in "$p") echo pat-quoted-bad;; *) echo pat-quoted-ok;; esac'
    sleep 0.15
    # Bash parameter expansion operators.
    printf '%s\n' 'v=/usr/bin/bash.exe; echo p=${v##*/} d=${v%/*} s=${v#*/} ext=${v%.*}'
    sleep 0.15
    printf '%s\n' 'echo sub=${v:5:3} neg=${v: -4} len=${#v}'
    sleep 0.15
    printf '%s\n' 't=abcabc; echo rep=${t/a/X} all=${t//a/X} pre=${t/#abc/A} suf=${t/%abc/A} amp=${t/b/[&]}'
    sleep 0.15
    printf '%s\n' 'u=AbC; echo cs=${u^^},${u,,},${u^},${u,}; ref=u; echo ind=${!ref}'
    sleep 0.15
    # Arithmetic command, assignments, ++/--, comma, ** and C-style for.
    printf '%s\n' 'i=0; (( i += 2 )); (( i++ )); (( 2**3 == 8 )) && echo arith-ok-$i'
    sleep 0.15
    printf '%s\n' '(( a=1, b=2, a+=b )); echo comma=$a,$b; echo assign=$((a*=2)) bit=$(( (1<<4) | 3 ))'
    sleep 0.15
    printf '%s\n' 's=0; for ((i=0; i<5; i++)); do s=$((s+i)); done; echo forsum=$s,i=$i'
    sleep 0.15
    # Read-only VFS fallback: real initramfs files, test ops and source.
    printf '%s\n' 'cat /etc/version'
    sleep 0.15
    printf '%s\n' 'read line < /etc/motd; echo vfs-read=$line'
    sleep 0.15
    printf '%s\n' '[ -f /etc/motd ] && [ -d /etc ] && [ ! -d /etc/motd ] && echo vfs-test-ok; grep -q Welcome /etc/motd && echo vfs-grep-ok'
    sleep 0.15
    printf '%s\n' 'source /etc/hello.sh'
    sleep 0.20
    # Multiline case: continuation prompt and accumulation.
    printf '%s\n' 'case foo in'
    sleep 0.20
    printf '%s\n' 'f*) echo multi-case-ok;;'
    sleep 0.15
    printf '%s\n' 'esac'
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
check_line "case-star-ok"
check_line "case-class-ok"
check_line "case-alt-ok"
check_line "pat-unquoted-ok"
check_line "pat-quoted-ok"
if grep -qxF "case-bad" "$NORM" || grep -qxF "pat-quoted-bad" "$NORM"; then
    echo "FAIL : quoted pattern matched a glob"
    exit 1
fi
echo "ok   : quoted patterns stay literal"
check_line "p=bash.exe d=/usr/bin s=usr/bin/bash.exe ext=/usr/bin/bash"
check_line "sub=bin neg=.exe len=17"
check_line "rep=aXbcabc all=aXbcaXbc pre=Aabc suf=abcA amp=ab[b]cabc"
check_line "cs=ABC,abc,AbC,abC"
check_line "ind=AbC"
check_line "arith-ok-3"
check_line "comma=3,2"
check_line "assign=6 bit=19"
check_line "forsum=10,i=5"
check_line "ZerOS userland initramfs ready"
check_line "vfs-read=Welcome to ZerOS!"
check_line "vfs-test-ok"
check_line "vfs-grep-ok"
check_line "vfs-source-42"
check_line "multi-case-ok"
check_line "multi-5"
check_line "joined-part"
check "> echo multi-"
check "zbash: unexpected reserved word"
check_line "alive-after-error"
check "rebooting..."

echo "BASH CHECKS PASSED"
