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


def send_text(mon, text, delay=0.06):
    for ch in text:
        key = "spc" if ch == " " else ch
        mon.sendall(("sendkey %s\n" % key).encode())
        time.sleep(delay)


def send_key(mon, key, delay=0.12):
    mon.sendall(("sendkey %s\n" % key).encode())
    time.sleep(delay)


ok = False
try:
    if not wait_for(lambda: "zerox> " in read_log(), 15.0):
        print("FAIL: kernel shell did not start (serial log empty or no prompt)")
        sys.exit(1)

    mon = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    mon.connect(SOCK)
    time.sleep(0.2)

    for text in ("help", "memtest"):
        send_text(mon, text)
        send_key(mon, "ret")
        time.sleep(0.35)

    wait_for(lambda: "memtest: PASS" in read_log(), 5.0)

    # PS/2 line editing: arrows, insert, backspace, history replay.
    send_text(mon, "echo abcd")
    send_key(mon, "left")
    send_key(mon, "left")
    send_key(mon, "x")
    send_key(mon, "ret")
    if not wait_for(lambda: "\nabxcd\n" in read_log(), 3.0):
        pass

    send_text(mon, "echo okz")
    send_key(mon, "backspace")
    send_key(mon, "ret")
    if not wait_for(lambda: read_log().count("\nok\n") >= 1, 3.0):
        pass
    send_key(mon, "up")
    send_key(mon, "ret")
    if not wait_for(lambda: read_log().count("\nok\n") >= 2, 3.0):
        pass

    # Ctrl+Left word motion and Ctrl+C cancellation from the PS/2 driver.
    send_text(mon, "echo one two")
    send_key(mon, "ctrl-left")
    send_text(mon, "mid ")
    send_key(mon, "ret")
    if not wait_for(lambda: "\none mid two\n" in read_log(), 3.0):
        pass

    send_text(mon, "echo discarded")
    send_key(mon, "ctrl-c")
    send_text(mon, "echo aftercancel")
    send_key(mon, "ret")
    if not wait_for(lambda: "\naftercancel\n" in read_log(), 3.0):
        pass

    mon.close()
    time.sleep(0.2)

    log = read_log()
    checks = [
        "zerox> help",
        "Zerox kernel shell commands:",
        "zerox> memtest",
        "memtest: PASS",
        "\nabxcd\n",
        "\none mid two\n",
        "echo discarded^C\n",
        "\naftercancel\n",
    ]
    for item in checks:
        if item in log:
            print("ok   : kbd -> %r" % item)
        else:
            print("FAIL : kbd -> missing %r" % item)
            sys.exit(1)
    if log.count("\nok\n") >= 2:
        print("ok   : kbd -> history replay printed ok twice")
    else:
        print("FAIL : kbd -> history replay did not rerun echo ok")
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
