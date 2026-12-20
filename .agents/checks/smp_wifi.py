#!/usr/bin/env python3
"""Wi-Fi under SMP: reboot, wait for the stored network, load both interfaces, repeat.

Read-only for the board (no flash writes); each cycle reopens the USB console, which resets the board. Needs dualcore_web_demo with
stored Wi-Fi credentials and its USB console. Full serial log: ~/.cache/run-logs/smp_wifi_serial.log.
Usage: smp_wifi.py <ethernet-ip> [cycles=10] [load_seconds=20]
"""

import json
import os
import re
import shutil
import ssl
import subprocess
import sys
import threading
import time
import urllib.request

import serial

PORT = "/dev/ttyACM0"
TLS = ssl._create_unverified_context()
ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
BAD = re.compile(r"assert|abort|FATAL|exception|cannot pin|stack overflow|mcause", re.I)
LOG = os.path.expanduser("~/.cache/run-logs/smp_wifi_serial.log")


def attach_usb():
    """Re-attach the board's USB-Serial/JTAG (303a:1001) to WSL when its port is gone."""
    if os.path.exists(PORT) or shutil.which("usbipd.exe") is None:
        return
    out = subprocess.run(["usbipd.exe", "list"], capture_output=True, text=True).stdout
    for line in out.splitlines():
        if "303a:1001" in line:
            subprocess.run(["usbipd.exe", "attach", "--wsl", "--busid", line.split()[0]],
                           capture_output=True)
    for _ in range(20):
        if os.path.exists(PORT):
            time.sleep(1)
            return
        time.sleep(0.5)


class Console:
    """Serial reader that keeps the whole log, the text of this boot and the bad lines."""

    def __init__(self, log):
        attach_usb()
        self.link = serial.Serial()
        self.link.port, self.link.baudrate, self.link.timeout = PORT, 115200, 0.2
        self.link.write_timeout = 2
        self.link.dtr, self.link.rts = False, False
        self.link.open()  # can reset the board
        self.log, self.text, self.bad = log, "", []
        self.lock = threading.Lock()
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        while not self.stop.is_set():
            data = ANSI.sub("", self.link.read(4096).decode(errors="replace"))
            if not data:
                continue
            self.log.write(data)
            self.log.flush()
            with self.lock:
                self.text += data
                self.bad += [l.strip() for l in data.splitlines() if BAD.search(l)]

    def wait(self, pattern, seconds):
        end = time.time() + seconds
        while time.time() < end:
            with self.lock:
                if re.search(pattern, self.text):
                    return True
            time.sleep(0.2)
        return False

    def close(self):
        self.stop.set()
        self.thread.join()
        self.link.close()


def get(url, timeout=5):
    return urllib.request.urlopen(url, context=TLS, timeout=timeout).read()


def load(urls, seconds):
    """GET each URL in a loop from its own thread; return (ok, errors)."""
    count, lock, stop = [0, 0], threading.Lock(), threading.Event()

    def worker(url):
        while not stop.is_set():
            try:
                get(url, 10)
                idx = 0
            except OSError:
                idx = 1
            with lock:
                count[idx] += 1

    threads = [threading.Thread(target=worker, args=(u,)) for u in urls]
    for t in threads:
        t.start()
    time.sleep(seconds)
    stop.set()
    for t in threads:
        t.join()
    return count


def main():
    eth = sys.argv[1]
    cycles = int(sys.argv[2]) if len(sys.argv) > 2 else 10
    seconds = int(sys.argv[3]) if len(sys.argv) > 3 else 20
    passed, total = 0, [0, 0]
    with open(LOG, "w") as log:
        bad = []
        for i in range(1, cycles + 1):
            con = Console(log)
            log.write(f"\n===== cycle {i} =====\n")
            if not con.wait(r"\[WIFI\] connected", 60):
                print(f"cycle {i}: no Wi-Fi connection in 60 s")
                bad += con.bad
                con.close()
                break
            con.wait(r"\[NET\] IPv4=", 20)
            try:
                st = json.loads(get(f"https://{eth}/api/status"))
            except OSError as e:
                print(f"cycle {i}: Ethernet status failed: {e}")
                bad += con.bad
                con.close()
                break
            wifi = st.get("wifi_ip", "")
            if not wifi:
                print(f"cycle {i}: no Wi-Fi IP in /api/status")
                bad += con.bad
                con.close()
                break
            ok, err = load([f"https://{wifi}/api/status", f"https://{wifi}/api/status",
                            f"https://{wifi}/docs", f"https://{eth}/api/status"], seconds)
            total[0] += ok
            total[1] += err
            if err == 0 and ok > 0 and not con.bad:
                passed += 1
            else:
                print(f"cycle {i}: http ok/err={ok}/{err} bad={con.bad[-3:]}")
            bad += con.bad
            con.close()
    print(f"{'OK' if passed == cycles else 'FAIL'}: {passed}/{cycles} Wi-Fi cycles; "
          f"http ok/err={total[0]}/{total[1]}; bad lines={len(bad)}; log {LOG}")
    sys.exit(0 if passed == cycles else 1)


main()
