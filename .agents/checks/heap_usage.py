#!/usr/bin/env python3
"""System heap use of dualcore_web_demo after each phase, read from the USB console.

Reboots the board and starts BLE scans; no flash writes. Needs stored Wi-Fi credentials.
"max. allocated" is the high-water mark since boot, so each line includes the earlier phases.
Usage: heap_usage.py <ethernet-ip> [load_seconds=30]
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

PORT = os.environ.get("BOARD_PORT", "/dev/ttyACM0")
TLS = ssl._create_unverified_context()
ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
BAD = re.compile(r"assert|abort|FATAL|exception|stack overflow|mcause", re.I)
CLIENTS = 6
bad = []


def attach_usb():
    """Re-attach the board's USB-Serial/JTAG (303a:1001) to WSL when its port is gone."""
    if not os.path.exists(PORT) and shutil.which("usbipd.exe"):
        out = subprocess.run(["usbipd.exe", "list"], capture_output=True, text=True).stdout
        for line in out.splitlines():
            if "303a:1001" in line:
                subprocess.run(["usbipd.exe", "attach", "--wsl", "--busid", line.split()[0]],
                               capture_output=True)
    for _ in range(40):
        if os.path.exists(PORT):
            return
        time.sleep(0.5)


def shell(cmd, seconds=3):
    """Run one shell command and return the console text, logs included."""
    for attempt in range(20):
        attach_usb()
        link = serial.Serial()
        link.port, link.baudrate, link.timeout, link.write_timeout = PORT, 115200, 0.1, 2
        try:
            link.open()
            break
        except serial.SerialException:
            if attempt == 19:
                raise
            time.sleep(0.5)
    text, end = "", time.time() + seconds
    with link:
        link.write((cmd + "\r").encode())
        while time.time() < end:
            text += link.read(4096).decode(errors="replace")
    text = ANSI.sub("", text)
    bad.extend(l.strip() for l in text.splitlines() if BAD.search(l))
    return text


def reset():
    """Watchdog-reset the chip with a read-only esptool command."""
    attach_usb()
    subprocess.run([sys.executable, "-m", "esptool", "--port", PORT, "--after",
                    "watchdog-reset", "chip-id"], check=True, capture_output=True, timeout=30)
    for _ in range(15):  # commands sent while the board boots are lost
        uptime = re.search(r"Uptime: (\d+) ms", shell("kernel uptime", 2))
        if uptime:
            if int(uptime.group(1)) > 60000:
                break
            return
    raise SystemExit("board did not reset")


def heap(phase):
    """Print the heap statistics after a phase."""
    for _ in range(5):
        text = shell("kernel heap", 2)
        found = re.search(r"free:\s+(\d+)\s+allocated:\s+(\d+)\s+max\. allocated:\s+(\d+)", text)
        if found:
            free, used, peak = map(int, found.groups())
            print(f"{phase:<12} allocated={used:<6} peak={peak:<6} min_free={used + free - peak}")
            return
        time.sleep(1)
    print(f"{phase:<12} no answer from the shell")
    raise SystemExit(1)


def get(url, data=None):
    with urllib.request.urlopen(urllib.request.Request(url, data=data), timeout=10,
                                context=TLS) as rsp:
        return rsp.read()


def load(urls, seconds, during=None):
    """Request the URLs from parallel clients; return [ok, errors]."""
    count, end = [0, 0], time.time() + seconds

    def worker(url):
        while time.time() < end:
            try:
                get(url)
                count[0] += 1
            except OSError:
                count[1] += 1
                time.sleep(0.5)

    threads = [threading.Thread(target=worker, args=(urls[i % len(urls)],))
               for i in range(CLIENTS)]
    for thread in threads:
        thread.start()
    if during:
        time.sleep(5)
        during()
    for thread in threads:
        thread.join()
    return count


def main():
    eth = sys.argv[1]
    seconds = int(sys.argv[2]) if len(sys.argv) > 2 else 30
    reset()
    heap("boot")
    wifi = ""
    for _ in range(40):
        try:
            wifi = json.loads(get(f"https://{eth}/api/status")).get("wifi_ip", "")
        except OSError:
            pass
        if wifi and wifi != "0.0.0.0":
            break
        time.sleep(2)
    if not wifi:
        print("no Wi-Fi IP in /api/status")
        return 1
    time.sleep(3)
    heap("wifi")

    def ble_scan():
        try:
            get(f"https://{eth}/api/bt/scan", b"")
        except OSError as err:
            print(f"BLE scan request failed: {err}")

    ble_scan()
    time.sleep(8)
    heap("ble-scan")
    urls = [f"https://{eth}/api/status", f"https://{wifi}/api/status", f"https://{wifi}/docs"]
    ok, err = load(urls, seconds)
    heap("https")
    ok2, err2 = load(urls, seconds, during=ble_scan)
    heap("https+ble")
    print(f"{'OK' if not bad else 'FAIL'}: http ok/err={ok + ok2}/{err + err2} "
          f"bad lines={len(bad)} {bad[-3:] if bad else ''}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
