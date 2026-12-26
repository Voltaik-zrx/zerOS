#!/usr/bin/env python3
"""PS/2 keyboard smoke test: type into the guest via QEMU monitor sendkey."""
import os
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT)

ISO = "build/zeros.iso"
SOCK = "build/zerox-mon.sock"
LOG = "build/zerox-kbd.log"

for path in (SOCK, LOG):
    try:
        os.unlink(path)
    except FileNotFoundError:
        pass


def wait_for(predicate, timeout):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if predicate():
            return True
        time.sleep(0.05)
    return False


def read_log():
    try:
        with open(LOG, "r", errors="replace") as f:
            return f.read()
    except FileNotFoundError:
        return ""


proc = subprocess.Popen(
    [
        "qemu-system-x86_64",
        "-cdrom", ISO,
        "-m", "64M",
        "-display", "none",
        "-serial", "file:" + LOG,
        "-monitor", "unix:" + SOCK + ",server,nowait",
        "-no-reboot",
    ],
    stderr=subprocess.DEVNULL,
)

ok = False
try:
    if not wait_for(lambda: "zerox> " in read_log(), 15.0):
        print("FAIL: kernel shell did not start (serial log empty or no prompt)")
        sys.exit(1)

    mon = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    mon.connect(SOCK)
    time.sleep(0.2)

    for text in ("help", "memtest"):
        for ch in text:
            mon.sendall(("sendkey %s\n" % ch).encode())
            time.sleep(0.08)
        mon.sendall(b"sendkey ret\n")
        time.sleep(0.4)

    wait_for(lambda: "memtest: PASS" in read_log(), 5.0)
    mon.close()
    time.sleep(0.2)

    log = read_log()
    checks = [
        "zerox> help",
        "Zerox kernel shell commands:",
        "zerox> memtest",
        "memtest: PASS",
    ]
    for item in checks:
        if item in log:
            print("ok   : kbd ->", item)
        else:
            print("FAIL : kbd -> missing %r" % item)
            sys.exit(1)
    ok = True
finally:
    proc.terminate()
    try:
        proc.wait(timeout=3)
    except subprocess.TimeoutExpired:
        proc.kill()
    if not ok:
        print("--- serial log ---")
        print(read_log())

print("KEYBOARD CHECKS PASSED")
