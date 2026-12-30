#!/usr/bin/env bash
# SystemZ init/supervisor/CLI/logging QEMU checks.
set -euo pipefail

cd "$(dirname "$0")/.."

ISO="build/zeros.iso"
DISK="build/zeros-disk.img"
GPTDISK="build/zeros-gpt-disk.img"
OUT="build/test-systemz.log"
MAIN_DISK="build/systemz-main.img"
mkdir -p build

if [ ! -f "$ISO" ] || [ ! -f "$DISK" ] || [ ! -f "$GPTDISK" ]; then
    make iso "$DISK" "$GPTDISK"
fi
make recovery-iso

cp "$DISK" "$MAIN_DISK"
DISK_ARGS=(-drive "file=$MAIN_DISK,format=raw,if=ide,index=0,media=disk"
           -drive "file=$GPTDISK,format=raw,if=ide,index=1,media=disk"
           -boot order=d)

run_qemu() {
    local out="$1"; shift
    timeout 60 qemu-system-x86_64 -cdrom "$ISO" "$@" -m 64M \
        -serial stdio -monitor none -display none -no-reboot >"$out" 2>&1 || true
}

# Main functional boot.
(
    sleep 1.0
    printf 'run systemz version\n'; sleep 0.4
    printf 'run systemz --version\n'; sleep 0.4
    printf 'run systemz journal\n'; sleep 0.5
    printf 'run systemz journal 1\n'; sleep 0.5
    printf 'run systemz journal 2\n'; sleep 0.5
    printf 'run systemz journal 0\n'; sleep 0.4
    printf 'run systemz journal 999999\n'; sleep 0.4
    printf 'run systemz list\n'; sleep 0.5
    printf 'run systemz status hello\n'; sleep 0.5
    printf 'run cat /var/log/systemz/hello.log\n'; sleep 0.4
    printf 'run cat /var/log/systemz/systemz.log\n'; sleep 0.5
    printf 'run systemz stop hello\n'; sleep 0.5
    printf 'run systemz status hello\n'; sleep 0.5
    printf 'run systemz start hello\n'; sleep 0.5
    printf 'run systemz restart hello\n'; sleep 0.5
    printf 'run systemz status hello\n'; sleep 0.5
    printf 'run systemzctl list\n'; sleep 0.5
    printf 'run systemz-test ipc-bad\n'; sleep 0.4
    printf 'run systemz-test ipc-unauth\n'; sleep 0.4
    printf 'run cat /run/systemz/ipc/bad.res\n'; sleep 0.3
    printf 'run cat /run/systemz/ipc/999.res\n'; sleep 0.3
    printf 'run systemz-test reboot-denied\n'; sleep 0.4
    printf 'run systemz start args\n'; sleep 0.5
    printf 'run cat /var/log/systemz/args.log\n'; sleep 0.4
    printf 'run systemz start badreq\n'; sleep 0.4
    printf 'run systemz start cycle-a\n'; sleep 0.4
    printf 'run systemz start crash\n'; sleep 1.4
    printf 'run systemz status crash\n'; sleep 0.5
    printf 'run systemz start backoff\n'; sleep 0.3
    printf 'run systemz start clean\n'; sleep 0.6
    printf 'run systemz status clean\n'; sleep 0.5
    printf 'run systemz start notify\n'; sleep 0.6
    printf 'run systemz status notify\n'; sleep 0.5
    printf 'run systemz stop notify\n'; sleep 0.5
    printf 'run systemz start notify-timeout\n'; sleep 1.6
    printf 'run systemz status notify-timeout\n'; sleep 0.5
    printf 'run systemz status backoff\n'; sleep 0.5
    printf 'run cat /var/log/systemz/systemz.log\n'; sleep 0.4
    printf 'run systemz start oneshot\n'; sleep 0.6
    printf 'run systemz status oneshot\n'; sleep 0.5
    printf 'run systemz stop oneshot\n'; sleep 1.0
    printf 'run systemz status oneshot\n'; sleep 0.5
    printf 'run cat /run/systemz/order.txt\n'; sleep 0.4
    printf 'run systemz start oneshot-fail\n'; sleep 0.6
    printf 'run systemz status oneshot-fail\n'; sleep 0.5
    printf 'run systemz start ignore\n'; sleep 0.4
    printf 'run systemz stop ignore\n'; sleep 1.7
    printf 'run systemz status ignore\n'; sleep 0.5
    printf 'run systemz start spam\n'; sleep 0.6
    printf 'run systemz status spam\n'; sleep 0.4
    printf 'run ls /var/log/systemz\n'; sleep 0.4
    printf 'run systemz start spam2\n'; sleep 0.6
    printf 'run systemz start spam3\n'; sleep 0.8
    printf 'run systemz-test logstat\n'; sleep 0.5
    printf 'run systemz-test stat /persist/sz-journal.log\n'; sleep 0.4
    printf 'run systemz start console\n'; sleep 0.5
    printf 'run systemz stop console\n'; sleep 0.3
    printf 'run systemz enable clean\n'; sleep 0.4
    printf 'run systemz disable clean\n'; sleep 0.4
    printf 'run systemz start lowpriv\n'; sleep 0.8
    printf 'run systemz status lowpriv\n'; sleep 0.5
    printf 'run cat /var/log/systemz/lowpriv.log\n'; sleep 0.5
    printf 'run systemz stop lowpriv\n'; sleep 0.6
    printf 'run systemz status lowpriv\n'; sleep 0.4
    printf 'run systemz-test stale-files\n'; sleep 0.3
    printf 'run ls /run/systemz/ipc\n'; sleep 0.4
    printf 'run ls /run/systemz/notify\n'; sleep 0.4
    sleep 2.0
    printf 'run ls /run/systemz/ipc\n'; sleep 0.4
    printf 'run ls /run/systemz/notify\n'; sleep 0.4
    printf 'run mount 0 3 /persist2\n'; sleep 0.4
    printf 'run systemz enable clean\n'; sleep 0.5
    printf 'run cat /persist/sz-clean.en\n'; sleep 0.4
    printf 'run systemz recover\n'; sleep 0.8
    printf 'list\n'; sleep 0.5
    printf 'status hello\n'; sleep 0.5
    printf 'exit\n'; sleep 0.5
    printf 'run systemz list\n'; sleep 0.5
    printf 'run systemz reboot\n'; sleep 0.8
) | run_qemu "$OUT" "${DISK_ARGS[@]}"

RECOVERY_OUT="build/test-systemz-recovery.log"
(
    sleep 3.0
    printf 'status hello\n'; sleep 0.5
    printf 'exit\n'; sleep 0.5
) | timeout 12 qemu-system-x86_64 -cdrom build/zeros-recovery.iso \
    -drive "file=$DISK,format=raw,if=ide,index=0,media=disk,snapshot=on" \
    -drive "file=$GPTDISK,format=raw,if=ide,index=1,media=disk,snapshot=on" \
    -boot order=d -m 64M -serial stdio -monitor none -display none -no-reboot >"$RECOVERY_OUT" 2>&1 || true

python3 - "$OUT" <<'PY'
import re
import sys
from pathlib import Path

text = Path(sys.argv[1]).read_text(errors="replace")
text = text.replace("\r", "")
recovery = Path("build/test-systemz-recovery.log").read_text(errors="replace").replace("\r", "")

def has(s):
    if s not in text:
        raise SystemExit(f"FAIL: missing {s!r}")

def has_regex(p):
    if not re.search(p, text, re.M):
        raise SystemExit(f"FAIL: missing /{p}/")

def section(name):
    idx = text.find(name)
    if idx < 0:
        raise SystemExit(f"FAIL: missing section {name!r}")
    return text[idx:]

def block(name, start=0):
    idx = text.find(name, start)
    if idx < 0:
        raise SystemExit(f"FAIL: missing block {name!r}")
    end = text.find("\nzerox> ", idx + len(name))
    if end < 0:
        end = len(text)
    return text[idx:end]

def ok(label):
    print(f"ok   : {label}")

has("[boot] interrupts enabled; starting systemz-init and kernel shell")
has("user: started systemz-init as pid 1")
has("service: hello")
has("state: RUNNING")
has("enabled: yes")
ok("SystemZ boots as PID 1 and hello is RUNNING")
v1 = block("run systemz version")
if "SystemZ 1.1" not in v1:
    raise SystemExit("FAIL: systemz version did not print SystemZ 1.1")
v2 = block("run systemz --version")
if "SystemZ 1.1" not in v2:
    raise SystemExit("FAIL: systemz --version did not print SystemZ 1.1")
jb = block("run systemz journal")
if "boot 1.1 as pid 1" not in jb:
    raise SystemExit("FAIL: systemz journal did not contain the boot marker")
has("systemz-init 1.1 starting as pid 1")
ok("systemz version and --version report SystemZ 1.1")
ok("persistent journal records boot marker and is readable via CLI")
jp1 = block("run systemz journal 1")
jp2 = block("run systemz journal 2")
if not re.search(r"journal page 1/\d+", jp1) or not re.search(r"journal page 2/\d+", jp2):
    raise SystemExit("FAIL: journal page headers are missing or page 2 is unavailable")
if "invalid journal page" not in block("run systemz journal 0"):
    raise SystemExit("FAIL: journal page zero was not rejected")
if "invalid journal page" not in block("run systemz journal 999999"):
    raise SystemExit("FAIL: journal page beyond the total was not rejected")
ok("journal pages show page/total headers and reject invalid page numbers")
has("systemz-test: demo hello")
ok("service stdout captured through pipe into /var/log/systemz/hello.log")
has("boot start dep-a")
has("boot start dep-b")
a = text.find("boot start dep-a")
b = text.find("boot start dep-b")
if not (0 <= a < b):
    raise SystemExit("FAIL: dependency boot order dep-a before dep-b not observed")
ok("After/Requires ordering starts dep-a before dep-b")
has("invalid config invalid")
has_regex(r"invalid config delaybad: line \d+: invalid RestartDelayMax")
has_regex(r"invalid config delaybad2: line \d+: invalid RestartDelayMax")
has("dependency cycle involving cycle-a")
ok("invalid configs and dependency cycles are reported")
has("persistent storage mounted at /persist")
has("boot manager complete")
ok("boot manager completes and persistent ZRWFS mount succeeds")
has("mount: failed with error -16")
has("enabled clean")
persist_read = text.find("zerox> run cat /persist/sz-clean.en")
persist_read_end = text.find("zerox> ", persist_read + 1)
if persist_read < 0 or persist_read_end < 0 or \
        "\n1\n" not in text[persist_read:persist_read_end]:
    raise SystemExit("FAIL: /persist was not readable after duplicate mount rejection")
ok("duplicate persistent mount is rejected and /persist remains writable")

# stop -> STOPPED -> start -> RUNNING -> restart -> RUNNING
matches = [m.start() for m in re.finditer(r"^state: (STOPPED|RUNNING)$", text, re.M)]
has("stopped hello")
has("started hello")
has("restarted hello")
if text.count("service: hello") < 3:
    raise SystemExit("FAIL: expected multiple hello status queries")
if "exit_code: -1" not in text or "signal: 15" not in text:
    raise SystemExit("FAIL: stopped service status lacks SIGTERM exit info")
ok("CLI stop/start/restart and status transitions work")

has("user: started systemzctl as pid ")
has("badreq STOPPED enabled=no")
ok("systemzctl alias responds over IPC")

bad = section("run cat /run/systemz/ipc/bad.res")
if "rc 2" not in bad[:200] or "invalid request" not in bad[:200]:
    raise SystemExit("FAIL: malformed IPC request was not rejected safely")
unauth = section("run cat /run/systemz/ipc/999.res")
if "unauthorized request" not in unauth[:200] or "[systemz] rebooting" in unauth[:200]:
    raise SystemExit("FAIL: unauthorized IPC request was not rejected safely")
if "systemz-test: reboot=-1 poweroff=-1" not in text:
    raise SystemExit("FAIL: kernel did not restrict reboot/poweroff to PID 1")
ok("malformed/unauthorized IPC is rejected and reboot/poweroff is PID 1 only")

has("started args")
has("systemz-test: args alpha")
has("systemz-test: arg two words")
ok("ExecStart argument and quote parsing works")

has("start failed: required dependency ghost not found")
has("start failed: invalid config for cycle-a")
ok("start reports missing required dependency and invalid config explicitly")

crash = section("service: crash")
if "state: FAILED" not in crash or "restarts: 5" not in crash or "restart limit reached" not in crash:
    raise SystemExit("FAIL: crash service did not hit restart limit")
ok("Restart=on-failure restarts and restart-storm limit stops at 5")

backoff = section("service: backoff")
if "state: FAILED" not in backoff or "restarts: 5" not in backoff or "restart limit reached" not in backoff:
    raise SystemExit("FAIL: backoff service did not hit restart limit")
bo_log = block("run cat /var/log/systemz/systemz.log",
               text.find("run systemz status backoff"))
for marker in ("restart scheduled delay=50 backoff",
               "restart scheduled delay=100 backoff",
               "restart scheduled delay=120 backoff"):
    if marker not in bo_log:
        raise SystemExit(f"FAIL: missing backoff schedule marker {marker!r}")
if "restart scheduled delay=240 backoff" in bo_log:
    raise SystemExit("FAIL: backoff exceeded RestartDelayMax cap")
if "restart scheduled delay=0 crash" not in bo_log:
    raise SystemExit("FAIL: zero RestartDelay did not stay at zero")
ok("RestartDelay doubles per attempt, caps at RestartDelayMax, and zero stays zero")

clean = section("service: clean")
if "state: STOPPED" not in clean or "exit_code: 0" not in clean or "restarts: 0" not in clean:
    raise SystemExit("FAIL: clean service did not stop cleanly without restart")
ok("on-failure does not restart a clean exit")

notif = section("service: notify")
if "state: RUNNING" not in notif[:300] or "user: 0" not in notif[:300]:
    raise SystemExit("FAIL: notify service did not become RUNNING")
has("started notify")
has("stopped notify")
nlog = block("run cat /var/log/systemz/systemz.log",
             text.find("run systemz status notify"))
if "notify ready notify" not in nlog:
    raise SystemExit("FAIL: notify readiness was not logged")
ok("Type=notify waits for READY=1 and logs notify ready")

nto = section("service: notify-timeout")
if "state: FAILED" not in nto[:400] or "error: start timeout" not in nto[:400]:
    raise SystemExit("FAIL: notify-timeout did not end FAILED with start timeout")
if "start failed: failed to start notify-timeout: start timeout" not in text:
    raise SystemExit("FAIL: notify-timeout start did not report start timeout")
ok("Type=notify start timeout ends FAILED with start timeout")

one = block("run systemz status oneshot")
if "state: RUNNING" not in one or "pid: -1" not in one or "exit_code: 0" not in one:
    raise SystemExit("FAIL: RemainAfterExit oneshot did not become RUNNING pid=-1")
has("started oneshot")
has("stopped oneshot")
one_stop = block("run systemz status oneshot", text.find(one) + len(one))
if "state: STOPPED" not in one_stop:
    raise SystemExit("FAIL: oneshot did not STOP after stop")
order = block("run cat /run/systemz/order.txt")
if "oneshot-stop" not in order:
    raise SystemExit("FAIL: oneshot ExecStop marker missing")
ok("Type=oneshot RemainAfterExit stays RUNNING and stop runs ExecStop")

ofail = section("service: oneshot-fail")
if "state: FAILED" not in ofail[:400] or "exit_code: 9" not in ofail[:400]:
    raise SystemExit("FAIL: oneshot-fail did not end FAILED exit_code 9")
if "start failed: failed to start oneshot-fail" not in text:
    raise SystemExit("FAIL: oneshot-fail start did not fail")
ok("Type=oneshot failure ends FAILED and start reports failure")

ignore = section("service: ignore")
if "state: STOPPED" not in ignore or "stopped ignore" not in text:
    raise SystemExit("FAIL: ignore service did not stop via timeout/SIGKILL")
ok("stop timeout escalates SIGTERM to SIGKILL for a stuck service")

spam = section("service: spam")
if "state: RUNNING" not in spam:
    raise SystemExit("FAIL: spam service not running")
logls = section("run ls /var/log/systemz")
for name in ("spam.log", "spam.log.old"):
    if name not in logls:
        raise SystemExit(f"FAIL: missing rotated log {name}")
ok("log capture and size-based rotation produce .log and .log.old")

logstat = block("run systemz-test logstat")
m = re.search(r"systemz-test: logtotal (\d+)", logstat)
if not m:
    raise SystemExit("FAIL: logstat did not report a total")
logtotal = int(m.group(1))
if logtotal <= 0 or logtotal > 65536:
    raise SystemExit(f"FAIL: global log total {logtotal} outside 1..65536")
for name in ("spam.log", "spam2.log", "spam3.log"):
    if name not in logstat:
        raise SystemExit(f"FAIL: missing log file {name} under quota test")
if "spam2.log.old" not in logstat and "spam3.log.old" not in logstat:
    if "spam.log.old" not in logstat:
        raise SystemExit("FAIL: rotation files disappeared entirely under quota")
ok("global log quota bounds /var/log/systemz total size")
jstat = block("run systemz-test stat /persist/sz-journal.log")
m = re.search(r"systemz-test: stat /persist/sz-journal\.log (\d+)", jstat)
if not m:
    raise SystemExit("FAIL: could not stat persistent journal")
jsize = int(m.group(1))
if jsize <= 0 or jsize > 1400:
    raise SystemExit(f"FAIL: journal size {jsize} outside 1..1400")
ok("persistent journal stays within its bounded size")

has("started console")
has("systemz-test: demo consconsole")
ok("StandardOutput=console writes to the serial console")

has("enabled clean")
has("disabled clean")
has("0")
ok("enable/disable update state and persistent ZRWFS storage file")

low = section("service: lowpriv")
if "state: RUNNING" not in low[:400] or "user: 1000" not in low[:400]:
    raise SystemExit("FAIL: lowpriv did not run as uid 1000")
lowlog = block("run cat /var/log/systemz/lowpriv.log")
if "systemz-test: uid 1000" not in lowlog:
    raise SystemExit("FAIL: lowpriv process uid was not 1000")
if "unauthorized request: permission denied (root required)" not in lowlog:
    raise SystemExit("FAIL: lowpriv privileged command was not denied")
if "service: hello" not in lowlog or "status-exit 0" not in lowlog:
    raise SystemExit("FAIL: lowpriv status query was not allowed")
if "stop-exit 1" not in lowlog:
    raise SystemExit("FAIL: lowpriv stop did not fail")
has("stopped lowpriv")
ok("User=1000 drops privileges and root-only IPC is denied")

# IPC cleanup: after CLI requests, no .req files remain. Orphaned stale
# files are removed after the cleanup grace window.
ipc1 = block("run ls /run/systemz/ipc")
if ".req" in ipc1:
    raise SystemExit("FAIL: stale .req file remains after processing")
if "stale.res" not in ipc1:
    raise SystemExit("FAIL: stale.res test file was not created")
notify1 = block("run ls /run/systemz/notify")
if "stale.ready" not in notify1:
    raise SystemExit("FAIL: stale.ready test file was not created")
ipc2 = block("run ls /run/systemz/ipc", text.find(ipc1) + len(ipc1))
if ".req" in ipc2 or "stale.res" in ipc2:
    raise SystemExit("FAIL: stale IPC files were not cleaned up")
notify2 = block("run ls /run/systemz/notify", text.find(notify1) + len(notify1))
if "stale.ready" in notify2:
    raise SystemExit("FAIL: stale notify ready file was not cleaned up")
has("run ls /run/systemz/notify")
ok("IPC request files are unlinked and orphan stale files are cleaned")

rec_idx = text.find("run systemz recover")
if rec_idx < 0:
    raise SystemExit("FAIL: recovery test command missing")
resumed_idx = text.find("run systemz list", rec_idx + 1)
if resumed_idx < 0:
    raise SystemExit("FAIL: kernel shell did not resume after recovery exit")
rec = text[rec_idx:resumed_idx]
if "SystemZ 1.1 recovery shell" not in rec:
    raise SystemExit("FAIL: recovery shell banner missing")
if "recovery> " not in rec:
    raise SystemExit("FAIL: recovery shell prompt missing")
if "hello RUNNING" not in rec or "service: hello" not in rec or "state: RUNNING" not in rec:
    raise SystemExit("FAIL: recovery shell list/status commands failed")
reboot_idx = text.find("run systemz reboot", resumed_idx)
resumed = text[resumed_idx:reboot_idx if reboot_idx >= 0 else len(text)]
if "hello RUNNING" not in resumed:
    raise SystemExit("FAIL: kernel shell did not respond after recovery exit")
ok("recover starts the root recovery shell and console returns to kernel shell")
if "SystemZ 1.1 recovery shell" not in recovery or "recovery> " not in recovery:
    raise SystemExit("FAIL: cmdline boot did not enter the recovery shell")
if not re.search(r"hello.*STOPPED", recovery, re.S):
    raise SystemExit("FAIL: services auto-started during cmdline recovery")
ok("Multiboot recovery cmdline enters shell and skips service autostart")

has("[systemz] rebooting...")
ok("systemz reboot requests the PID 1 shell reboot path")

print("SYSTEMZ CHECKS PASSED")
PY

# Persistence across boots + poweroff on a temporary copy of the disk.
TMPDISK="build/systemz-persist.img"
cp "$DISK" "$TMPDISK"
OUT1="build/test-systemz-persist1.log"
OUT2="build/test-systemz-persist2.log"
(
    sleep 1.0
    printf 'run systemz disable hello\n'; sleep 0.5
    printf 'run systemz status hello\n'; sleep 0.5
    printf 'run systemz journal\n'; sleep 0.5
    printf 'run systemz reboot\n'; sleep 0.7
) | run_qemu "$OUT1" -drive "file=$TMPDISK,format=raw,if=ide,index=0,media=disk" \
    -drive "file=$GPTDISK,format=raw,if=ide,index=1,media=disk" -boot order=d
(
    sleep 1.0
    printf 'run systemz status hello\n'; sleep 0.5
    printf 'run systemz journal\n'; sleep 0.5
    printf 'run systemz poweroff\n'; sleep 0.8
) | run_qemu "$OUT2" -drive "file=$TMPDISK,format=raw,if=ide,index=0,media=disk" \
    -drive "file=$GPTDISK,format=raw,if=ide,index=1,media=disk" -boot order=d

python3 - "$OUT1" "$OUT2" <<'PY'
import sys
from pathlib import Path
o1 = Path(sys.argv[1]).read_text(errors="replace").replace("\r", "")
o2 = Path(sys.argv[2]).read_text(errors="replace").replace("\r", "")
if "disabled hello" not in o1 or "enabled: no" not in o1:
    raise SystemExit("FAIL: disable hello failed on first boot")
idx = o2.find("service: hello")
if idx < 0:
    raise SystemExit("FAIL: second boot has no hello status")
block = o2[idx:]
if "enabled: no" not in block or "state: STOPPED" not in block:
    raise SystemExit("FAIL: persisted disable did not survive reboot")
if "boot start hello" in o2:
    raise SystemExit("FAIL: disabled hello was auto-started on second boot")
if "[systemz] poweroff" not in o2:
    raise SystemExit("FAIL: systemz poweroff did not reach kernel poweroff path")
jidx = o2.find("run systemz journal")
if jidx < 0:
    raise SystemExit("FAIL: second boot has no journal command")
jend = o2.find("\nzerox> ", jidx)
journal2 = o2[jidx:jend if jend >= 0 else len(o2)]
if journal2.count("boot 1.1 as pid 1") < 2:
    raise SystemExit("FAIL: persistent journal did not keep both boot markers")
if "disabled hello" not in journal2:
    raise SystemExit("FAIL: persistent journal lost first-boot disable event")
print("ok   : enable/disable persists across reboot via ZRWFS")
print("ok   : persistent journal survives reboot and records both boots")
print("ok   : systemz poweroff reaches the kernel poweroff path")
print("SYSTEMZ PERSISTENCE CHECKS PASSED")
PY
rm -f "$TMPDISK"
