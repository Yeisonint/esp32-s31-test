#!/usr/bin/env python3
"""Flash erase/write/verify on the storage partition while HTTPS clients load the SMP build.

WRITES TO FLASH (storage_partition, 0xfb0000): run only when the user asked for it.
Needs the SMP build of dualcore_web_demo (CONFIG_FLASH_SHELL) and its USB console.
Usage: smp_flash.py <board-ip> [repeat=100] [size=0x1000]
"""

import re
import ssl
import sys
import threading
import time
import urllib.request

import serial

PORT = "/dev/ttyACM0"
OFFSET = "0xfb0000"
TLS = ssl._create_unverified_context()
ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")


def hammer(ip, stop, count):
    while not stop.is_set():
        try:
            urllib.request.urlopen(f"https://{ip}/api/status", context=TLS, timeout=5).read()
            count[0] += 1
        except OSError:
            count[1] += 1


def main():
    ip = sys.argv[1]
    repeat = sys.argv[2] if len(sys.argv) > 2 else "100"
    size = sys.argv[3] if len(sys.argv) > 3 else "0x1000"
    stop, count = threading.Event(), [0, 0]
    threads = [threading.Thread(target=hammer, args=(ip, stop, count)) for _ in range(3)]
    link = serial.Serial(PORT, 115200, timeout=0.2, write_timeout=2)
    while link.read(10000):  # drain the boot log
        pass
    for t in threads:
        t.start()
    link.write(f"flash test flash-controller@20500000 {OFFSET} {size} {repeat}\r".encode())
    text, end = "", time.time() + 50
    while time.time() < end and not re.search(r"test done|fail|FATAL|not found|must be", text, re.I):
        text += ANSI.sub("", link.read(4096).decode(errors="replace"))
    stop.set()
    for t in threads:
        t.join()
    alive = urllib.request.urlopen(f"https://{ip}/api/status", context=TLS, timeout=5).status == 200
    ok = "test done" in text and text.count("Verified OK.") >= int(repeat) and "fail" not in text.lower() and "FATAL" not in text and alive
    print(f"{'OK' if ok else 'FAIL'}: flash test x{repeat} of {size}; http ok/err={count[0]}/{count[1]} alive={alive}")
    print(f"verified={text.count('Verified OK.')}/{repeat}")
    sys.exit(0 if ok else 1)


main()
