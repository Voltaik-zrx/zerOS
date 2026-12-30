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
    printf '%s\n' 'read line <<< "here string"; echo here=$line'
    sleep 0.15
    printf '%s\n' 'name=ZerOS; read line <<EOF'
    printf '%s\n' 'hello $name'
    printf '%s\n' 'EOF'
    sleep 0.20
    printf '%s\n' 'echo heredoc=$line; read line <<"EOF"'
    printf '%s\n' '$name'
    printf '%s\n' 'EOF'
    sleep 0.20
    printf '%s\n' 'echo heredoc-literal=$line'
    sleep 0.15
    printf '%s\n' 'unknown-test-command 2> /redir-errors; unknown-test-command 2>> /redir-errors; echo err-lines=$(wc -l < /redir-errors); cat /redir-errors'
    sleep 0.20
    printf '%s\n' 'echo merged &> /redir-merged; echo merged-file=$(cat /redir-merged)'
    sleep 0.20
    printf '%s\n' 'unknown-test-command 2>&1 > /redir-snapshot; echo snapshot-bytes=$(wc -c < /redir-snapshot); rm /redir-errors /redir-merged /redir-snapshot'
    sleep 0.20
    printf '%s\n' "printf 'shared-vfs' > /tmp/zbash-vfs-share; echo vfs-shared=\$(cat /tmp/zbash-vfs-share)"
    sleep 0.20
    printf '%s\n' 'set -o pipefail; false | true; echo pipefail-status=$?; set +o pipefail; false | true; echo default-pipe-status=$?'
    sleep 0.20
    # Shell options: set -o listing, errexit, nounset and set -eu / set +eu.
    printf '%s\n' 'set -o'
    sleep 0.15
    printf '%s\n' 'set -eu; set -o; set +eu; set -o'
    sleep 0.20
    printf '%s\n' 'set -e; false; echo errexit-bad'
    sleep 0.18
    printf '%s\n' 'echo errexit-rc=$?; set +e'
    sleep 0.15
    printf '%s\n' 'set -e; true && false; echo and-bad'
    sleep 0.18
    printf '%s\n' 'set +e; echo and-reset'
    sleep 0.15
    printf '%s\n' 'set -e; if false; then echo if-bad; fi; false || echo or-ok; ! true; echo errexit-suppressed-ok; set +e'
    sleep 0.20
    printf '%s\n' 'set -e; f(){ false; echo f-in-if; }; if f; then echo if-yes; fi; set +e'
    sleep 0.20
    printf '%s\n' 'set -e; g(){ false; echo func-bad; }; g; echo func-bad2'
    sleep 0.18
    printf '%s\n' 'set +e; echo func-reset'
    sleep 0.15
    printf '%s\n' 'set -e; (false); echo sub-bad'
    sleep 0.18
    printf '%s\n' 'set +e; echo sub-reset'
    sleep 0.15
    printf '%s\n' 'set -e; { false && true; }; echo group-ok; set +e'
    sleep 0.18
    printf '%s\n' 'set -e; echo "cmdsub=$(false; echo cmdsub-ok)"; x=$(false); echo cmdsub-bad'
    sleep 0.22
    printf '%s\n' 'set +e; echo cmdsub-reset'
    sleep 0.15
    printf '%s\n' 'set -e; (( 0 )); echo arith-bad'
    sleep 0.18
    printf '%s\n' 'set +e; echo arith-reset'
    sleep 0.15
    printf '%s\n' 'set -u; echo "safe=${nounset_undef:-fallback-ok}"; echo "alt=[${nounset_undef+set}]"; e=""; echo "empty=[$e]"; set +u'
    sleep 0.20
    printf '%s\n' 'set -u; echo $nounset_missing; echo unbound-bad'
    sleep 0.18
    printf '%s\n' 'echo nounset-rc=$?; set +u'
    sleep 0.15
    printf '%s\n' 'set -u; echo $1; echo pos-bad'
    sleep 0.18
    printf '%s\n' 'set +u; echo pos-reset'
    sleep 0.15
    printf '%s\n' 'set -u; echo $((nounset_num+1)); echo num-bad'
    sleep 0.18
    printf '%s\n' 'set +u; echo num-reset'
    sleep 0.15
    printf '%s\n' 'set -u; echo "at=[$@]"; set +u; echo at-ok'
    sleep 0.15
    # IFS word splitting: custom delimiters, whitespace rules, empty fields and quoting.
    printf '%s\n' 'IFS=:; x="a:b:c"; printf "<%s>" $x; echo; echo "quoted=[$x]"; for f in $x; do echo "if=$f"; done; unset IFS'
    sleep 0.20
    printf '%s\n' 'IFS=:; e=":a::b:"; printf "<%s>" $e; echo; p=":a:"; printf "<%s>" pre$p; echo; unset IFS'
    sleep 0.20
    printf '%s\n' 'IFS=": "; m=" a : b "; printf "<%s>" $m; echo; n="a: :b"; printf "<%s>" $n; echo; unset IFS'
    sleep 0.20
    printf '%s\n' 'unset IFS; d="a   b"; printf "<%s>" $d; echo; q="a  b"; printf "<%s>" "$q"; echo'
    sleep 0.20
    printf '%s\n' 'IFS=; z="a b"; printf "E<%s>" $z; echo; IFS=:; w="a b"; printf "N<%s>" $w; echo; unset IFS'
    sleep 0.20
    printf '%s\n' 'IFS=: read ra rb <<< "x:y:z"; echo "readifs=$ra,$rb"; IFS=: read ra rb rc <<< "x:y:z"; echo "read3=$ra,$rb,$rc"; IFS= read ra rb <<< "x y"; echo "readempty=[$ra][$rb]"; unset IFS'
    sleep 0.20
    printf '%s\n' 'seq 2 2 6 | tail -n 1; basename /tmp/example.txt; dirname /tmp/example.txt; printf abcdef | head -c 3'
    sleep 0.20
    printf '%s\n' "printf 'one\\ntwo\\n' | cat -n"
    sleep 0.20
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
    # Current directory, relative paths, ls, and RAM/VFS overlay rules.
    printf '%s\n' 'echo dir0=$(pwd)'
    sleep 0.15
    printf '%s\n' 'cd /etc; echo dir1=$(pwd); cat version; ls /etc; cat ../readme.txt'
    sleep 0.20
    printf '%s\n' 'cd ..; echo dir2=$(pwd); cd /nope'
    sleep 0.15
    printf '%s\n' 'cd /etc/motd'
    sleep 0.15
    printf '%s\n' 'cd etc; echo dir3=$(pwd); [ -f motd ] && [ -d . ] && [ ! -d motd ] && echo rel-test-ok'
    sleep 0.20
    printf '%s\n' 'cd /; echo ram-rel-ok > lab.txt; cat lab.txt; ls lab.txt'
    sleep 0.20
    printf '%s\n' 'echo deny > /etc; echo write-dir-rc=$?'
    sleep 0.20
    printf '%s\n' 'ls /nope'
    sleep 0.15
    # RAM overlay directories: mkdir/rmdir/rm/touch and read-only VFS rules.
    printf '%s\n' 'mkdir /work; cd /work; touch note.txt; echo data > note.txt; ls /work'
    sleep 0.15
    printf '%s\n' 'mkdir -p /work/sub/deep; touch /work/sub/deep/x.txt; ls /work; cd /work/sub/deep; echo adir=$(pwd); cat x.txt'
    sleep 0.20
    printf '%s\n' 'touch /etc/motd; mkdir /etc; cd /work'
    sleep 0.15
    printf '%s\n' 'rm /work/sub; rmdir /work; echo errs-ok'
    sleep 0.15
    printf '%s\n' 'rm /work/sub/deep/x.txt; rmdir /work/sub/deep; rmdir /work/sub; cd /; rm -r /work; [ ! -e /work ] && echo ramdir-clean'
    sleep 0.20
    # RAM/VFS cp and mv: files, recursive copies, directories and errors.
    printf '%s\n' 'mkdir -p /work2/tree/sub; echo one > /work2/a.txt; echo deep > /work2/tree/sub/f; cp /work2/a.txt /work2/b.txt; echo cp1=$(cat /work2/b.txt) $(cat /work2/a.txt)'
    sleep 0.25
    printf '%s\n' 'cp /etc/version /work2/ver; cp /work2/a.txt /work2/tree; echo cp2=$(cat /work2/ver) $(cat /work2/tree/a.txt)'
    sleep 0.25
    printf '%s\n' 'cp -r /etc /work2/etc2; cp -r /work2/tree /work2/tcopy; echo cp3=$(cat /work2/etc2/version) $(cat /work2/tcopy/sub/f)'
    sleep 0.30
    printf '%s\n' 'cp /work2 /work2/x; cp /work2/a.txt /work2/a.txt'
    sleep 0.20
    printf '%s\n' 'mv /work2/b.txt /work2/c.txt; mv /work2/c.txt /work2/tree; echo mv1=$(cat /work2/tree/c.txt); [ ! -e /work2/c.txt ] && echo mv-gone'
    sleep 0.25
    printf '%s\n' 'echo old > /work2/c.txt; echo fresh > /work2/n.txt; mv /work2/n.txt /work2/c.txt; mv /work2/tree /work2/renamed; echo mv2=$(cat /work2/c.txt) $(cat /work2/renamed/sub/f)'
    sleep 0.30
    printf '%s\n' 'mv /work2/renamed /work2/renamed/sub; mv /etc/version /work2/v2'
    sleep 0.20
    printf '%s\n' 'rm -r /work2; [ ! -e /work2 ] && echo cpmv-clean'
    sleep 0.20
    # Pathname expansion (globs) over RAM + VFS, quoting and directory components.
    printf '%s\n' 'mkdir -p /glob/d1 /glob/d2; echo alpha > /glob/a.txt; echo beta > /glob/b.txt; echo gamma > /glob/c.log; touch /glob/.hidden; echo x > /glob/d1/x.txt; echo y > /glob/d2/y.txt'
    sleep 0.25
    printf '%s\n' 'cd /glob; echo G1: *.txt; echo G2: *; echo G3: .*; echo G4: missing*.zzz; echo G5: "*.txt"; echo G6: \*.txt'
    sleep 0.30
    printf '%s\n' 'echo G7: /etc/vers*; echo G8: ../glob/a*; echo G9: d*/; echo G10: */*.txt'
    sleep 0.30
    printf '%s\n' 'echo G11: ?.txt; echo G12: [ab].txt; echo G13: [!a].txt; echo G14: *.[tl]*'
    sleep 0.30
    printf '%s\n' 'for f in *.txt; do echo gf=$f; done; echo catglob=$(cat *.txt)'
    sleep 0.30
    printf '%s\n' 'x="*.txt"; echo G15: $x; echo G16: "$x"; echo G17: pre"*"post'
    sleep 0.25
    printf '%s\n' 'ls *.txt; cp *.txt d1; ls d1'
    sleep 0.25
    printf '%s\n' 'cd /; echo G18: /etc/*; echo G19: /glob/../etc/vers*'
    sleep 0.25
    printf '%s\n' 'rm -r /glob; [ ! -e /glob ] && echo glob-clean'
    sleep 0.20
    # Line tools: tail, sort, uniq over files and pipes.
    printf '%s\n' 'mkdir -p /tools; printf "b 2\nc 3\na 1\na 1\n" > /tools/s.txt; sort /tools/s.txt; echo sort-rc=$?'
    sleep 0.25
    printf '%s\n' 'sort -r /tools/s.txt; sort -u /tools/s.txt; printf "3\n2\n10\n1\n" | sort -n; printf "3\n2\n10\n1\n" | sort'
    sleep 0.30
    printf '%s\n' 'printf "x\ny\ny\nz\n" | sort | uniq; printf "x\ny\ny\n" | uniq -c'
    sleep 0.25
    printf '%s\n' 'printf "l1\nl2\nl3\nl4\nl5\n" > /tools/t.txt; tail -n 2 /tools/t.txt; tail /tools/t.txt | head -n 1; tail -n 0 /tools/t.txt; echo tail0-rc=$?'
    sleep 0.25
    printf '%s\n' 'tail -n 99 /tools/t.txt; tail -n abc /tools/t.txt; sort -q /tools/s.txt; echo err-rc=$?'
    sleep 0.25
    printf '%s\n' 'printf "a\nb\n" | tail; rm /tools/s.txt /tools/t.txt; cd /; rm -r /tools'
    sleep 0.20
    # tee, proc information devices, and the readable RAM block device.
    printf '%s\n' 'mkdir -p /tools; printf "tee-one\\ntee-two\\n" | tee /tools/tee.txt | wc -l; cat /tools/tee.txt; printf "tee-three\\n" | tee -a /tools/tee.txt >/dev/null; echo tee-lines=$(wc -l < /tools/tee.txt); rm /tools/tee.txt'
    sleep 0.25
    printf '%s\n' '[ $(wc -c < /proc/uptime) -gt 0 ] && grep -q MemTotal /proc/meminfo && grep -q "major minor" /proc/partitions && [ "$(wc -l < /proc/cmdline)" -eq 1 ] && echo proc-info-ok'
    sleep 0.20
    printf '%s\n' 'echo ram0-bytes=$(wc -c < /dev/ram0)'
    sleep 0.20
    # /dev/null device: writes discarded, reads empty, node permanent.
    printf '%s\n' 'echo hello > /dev/null; echo dn1=$?; [ -e /dev/null ] && [ -f /dev/null ] && echo dn2-exists'
    sleep 0.25
    printf '%s\n' 'printf "a\nb\n" >> /dev/null; cat /dev/null; echo dn3=$?; echo bytes=$(wc -c < /dev/null)'
    sleep 0.25
    printf '%s\n' 'ls /dev; cd /dev; pwd; cd /; rm /dev/null; mv /etc/version /dev/null'
    sleep 0.25
    printf '%s\n' 'echo data > /devnull.tmp; cp /devnull.tmp /dev/null; echo dn4=$?; rm /devnull.tmp'
    sleep 0.20
    # Interactive line editing, history and read from the console.
    printf 'echo abc'; sleep 0.12
    printf '\033[D\033[D'; sleep 0.08
    printf 'X\n'; sleep 0.20
    printf 'cho o'; sleep 0.12
    printf '\033[H'; sleep 0.08
    printf 'e'; sleep 0.08
    printf '\033[F'; sleep 0.08
    printf 'k\n'; sleep 0.20
    printf 'echo abcd'; sleep 0.12
    printf '\033[D\033[D\033[3~'; sleep 0.08
    printf '\n'; sleep 0.20
    printf 'echo keep drop'; sleep 0.12
    printf '\027'; sleep 0.08
    printf 'kept\n'; sleep 0.20
    printf 'garbage'; sleep 0.12
    printf '\025'; sleep 0.08
    printf 'echo clean-line\n'; sleep 0.20
    printf 'echo keepCUT'; sleep 0.12
    printf '\033[D\033[D\033[D\013'; sleep 0.08
    printf '\n'; sleep 0.20
    printf 'echo bks-oX'; sleep 0.12
    printf '\177'; sleep 0.08
    printf 'k\n'; sleep 0.20
    printf 'echo clr-ok'; sleep 0.12
    printf '\014'; sleep 0.08
    printf '\n'; sleep 0.20
    printf 'echo dXone'; sleep 0.12
    printf '\033[D\033[D\033[D\033[D\004'; sleep 0.08
    printf '\n'; sleep 0.20
    printf 'echo one two'; sleep 0.12
    printf '\033[1;5D'; sleep 0.08
    printf 'mid '; sleep 0.08
    printf '\n'; sleep 0.20
    printf 'echo aa bb'; sleep 0.12
    printf '\001\033[1;5C'; sleep 0.08
    printf ' X'; sleep 0.08
    printf '\n'; sleep 0.20
    # History: up twice replays the older command; down restores the draft.
    printf '%s\n' 'echo hist-one'
    sleep 0.15
    printf '%s\n' 'echo hist-two'
    sleep 0.15
    printf '\033[A\033[A\n'; sleep 0.20
    printf 'echo draft-ok'; sleep 0.12
    printf '\033[A\033[B'; sleep 0.08
    printf '\n'; sleep 0.20
    # Tab completion: command, RAM path, VFS directory, and relative path.
    printf 'ec\t'; sleep 0.15
    printf 'tab-cmd-ok\n'; sleep 0.20
    printf 'echo tabfile-ok > tabfile.txt\n'; sleep 0.15
    printf 'cat tabf\t'; sleep 0.15
    printf '\n'; sleep 0.20
    printf 'echo tabpath-ok > tc.txt\n'; sleep 0.15
    printf 'cat tc.t\t'; sleep 0.15
    printf '\n'; sleep 0.20
    printf 'cd /et\t'; sleep 0.15
    printf '\n'; sleep 0.15
    printf 'echo tabdir=$(pwd)\n'; sleep 0.15
    printf 'cd /\n'; sleep 0.15
    # Interactive read with prompt and field splitting from the keyboard.
    printf 'read -p "Name: " who\n'; sleep 0.15
    printf 'Zerox\n'; sleep 0.15
    printf 'echo got=$who\n'; sleep 0.15
    printf 'read a b\n'; sleep 0.15
    printf 'one two three\n'; sleep 0.15
    printf 'echo a=$a b=$b\n'; sleep 0.15
    printf 'reboot\n'
) | timeout 45 qemu-system-x86_64 -cdrom "$ISO" -m 64M -serial stdio \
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
check_line "here=here string"
check_line "heredoc=hello ZerOS"
check_line "heredoc-literal=\$name"
check_line "err-lines=2"
check_line "merged-file=merged"
check_line "snapshot-bytes=0"
check_line "zbash: unknown-test-command: command not found"
check_line "vfs-shared=shared-vfs"
check_line "pipefail-status=1"
check_line "default-pipe-status=0"
check_line "errexit off"
check_line "nounset off"
check_line "pipefail off"
check_line "errexit on"
check_line "nounset on"
check_line "errexit-rc=1"
check_line "and-reset"
check_line "or-ok"
check_line "errexit-suppressed-ok"
check_line "f-in-if"
check_line "if-yes"
check_line "func-reset"
check_line "sub-reset"
check_line "group-ok"
check_line "cmdsub=cmdsub-ok"
check_line "cmdsub-reset"
check_line "arith-reset"
check_line "safe=fallback-ok"
check_line "alt=[]"
check_line "empty=[]"
check_line "zbash: nounset_missing: unbound variable"
check_line "nounset-rc=1"
check_line "zbash: \$1: unbound variable"
check_line "pos-reset"
check_line "zbash: nounset_num: unbound variable"
check_line "num-reset"
check_line "at-ok"
check_line "<a><b><c>"
check_line "quoted=[a:b:c]"
check_line "if=a"
check_line "if=b"
check_line "if=c"
check_line "<><a><><b>"
check_line "<pre><a>"
check_line "<a><b>"
check_line "<a><><b>"
check_line "<a  b>"
check_line "E<a b>"
check_line "N<a b>"
check_line "readifs=x,y:z"
check_line "read3=x,y,z"
check_line "readempty=[x y][]"
for bad in errexit-bad and-bad if-bad func-bad func-bad2 sub-bad cmdsub-bad arith-bad unbound-bad pos-bad num-bad; do
    if grep -qxF "$bad" "$NORM"; then
        echo "FAIL : unexpected $bad after errexit/nounset error"
        exit 1
    fi
done
echo "ok   : errexit and nounset terminate the current input at the right point"
echo "ok   : IFS word splitting handles custom delimiters, empty fields and quoting"
check_line "6"
check_line "example.txt"
check_line "/tmp"
check_line "abc"
check "     1"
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
check_line "dir0=/"
check_line "dir1=/etc"
check_line "ZerOS userland initramfs ready"
check_line "hello.sh"
check_line "motd"
check_line "version"
check_line "ZerOS read-only Zerofs initramfs."
check_line "dir2=/"
check_line "bash: cd: /nope: No such file or directory"
check_line "bash: cd: /etc/motd: Not a directory"
check_line "dir3=/etc"
check_line "rel-test-ok"
check_line "ram-rel-ok"
check_line "lab.txt"
check_line "zbash: /etc: Is a directory"
check_line "write-dir-rc=1"
check_line "ls: cannot access '/nope': No such file or directory"
check_line "note.txt"
check_line "sub"
check_line "adir=/work/sub/deep"
check_line "touch: cannot touch '/etc/motd': Read-only file system"
check_line "mkdir: cannot create directory '/etc': File exists"
check_line "rm: cannot remove '/work/sub': Is a directory"
check_line "rmdir: failed to remove '/work': Directory not empty"
check_line "errs-ok"
check_line "ramdir-clean"
check_line "cp1=one one"
check_line "cp2=ZerOS userland initramfs ready one"
check_line "cp3=ZerOS userland initramfs ready deep"
check_line "cp: -r not specified; omitting directory '/work2'"
check_line "cp: '/work2/a.txt' and '/work2/a.txt' are the same file"
check_line "mv1=one"
check_line "mv-gone"
check_line "mv2=fresh deep"
check_line "mv: cannot move '/work2/renamed' to '/work2/renamed/sub': Invalid argument"
check_line "mv: cannot move '/etc/version' to '/work2/v2': Read-only file system"
check_line "cpmv-clean"
check_line "G1: a.txt b.txt"
check_line "G2: a.txt b.txt c.log d1 d2"
check_line "G3: .hidden"
check_line "G4: missing*.zzz"
check_line "G5: *.txt"
check_line "G6: *.txt"
check_line "G7: /etc/version"
check_line "G8: ../glob/a.txt"
check_line "G9: d1/ d2/"
check_line "G10: d1/x.txt d2/y.txt"
check_line "G11: a.txt b.txt"
check_line "G12: a.txt b.txt"
check_line "G13: b.txt"
check_line "G14: a.txt b.txt c.log"
check_line "gf=a.txt"
check_line "gf=b.txt"
check_line "catglob=alpha beta"
check_line "G15: a.txt b.txt"
check_line "G16: *.txt"
check_line "G17: pre*post"
check_line "G18: /etc/hello.sh /etc/motd /etc/systemz /etc/version"
check_line "G19: /glob/../etc/version"
check_line "glob-clean"
check_line "sort-rc=0"
check_line "a 1"
check_line "b 2"
check_line "c 3"
check_line "1"
check_line "2"
check_line "10"
check_line "1 x"
check_line "2 y"
check_line "l4"
check_line "l5"
check_line "l1"
check_line "tail0-rc=0"
check_line "tail: invalid line count"
check_line "sort: invalid option: -q"
check_line "err-rc=2"
check_line "tee-one"
check_line "tee-two"
check_line "tee-lines=3"
check_line "proc-info-ok"
check_line "ram0-bytes=65536"
check_line "dn1=0"
check_line "dn2-exists"
check_line "dn3=0"
check_line "bytes=0"
check_line "null"
check_line "/dev"
check_line "rm: cannot remove '/dev/null': Read-only file system"
check_line "mv: cannot move '/etc/version' to '/dev/null': Read-only file system"
check_line "dn4=0"
# Interactive editing results.
check_line "aXbc"
check_line "ok"
check_line "abd"
check_line "keep kept"
check_line "clean-line"
check_line "keep"
check_line "bks-ok"
check_line "clr-ok"
check_line "done"
check_line "one mid two"
check_line "X aa bb"
# History, completion, and interactive read.
hist_count=$(grep -cxF "hist-one" "$NORM" || true)
if [ "$hist_count" -ge 2 ]; then
    echo "ok   : history replayed hist-one"
else
    echo "FAIL : history did not replay hist-one (count=$hist_count)"
    exit 1
fi
check_line "draft-ok"
check_line "tab-cmd-ok"
check_line "tabfile-ok"
check_line "tabpath-ok"
check_line "tabdir=/etc"
check_line "got=Zerox"
check_line "a=one b=two three"
if grep -qF $'\x1b[2J' "$OUT"; then
    echo "ok   : Ctrl+L emitted ANSI clear screen"
else
    echo "FAIL : no ANSI clear screen sequence in output"
    exit 1
fi
if grep -qF $'\x1b[1;5D' "$NORM"; then
    echo "FAIL : raw Ctrl+Left sequence leaked into parsed output"
    exit 1
fi
check "rebooting..."

echo "BASH CHECKS PASSED"
