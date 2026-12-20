#!/usr/bin/env python3
"""Warm-reboot the flashed hello_dualcore N times and check the CPU1 probe line each time.

Writes to the console only the 'r' that asks the app to reboot. Exit status 1 on any failure.

Usage: hello_cpu1.py [reboots]      Environment: BOARD_PORT (default /dev/ttyACM0).
"""

import os
import sys
import time

import serial

PORT = os.environ.get("BOARD_PORT", "/dev/ttyACM0")


def wait_probe(link, seconds=8):
    """Return the probe line that follows a new boot banner, or None."""
    end = time.time() + seconds
    booted = False
    while time.time() < end:
        line = link.readline().decode(errors="replace").strip()
        booted = booted or "Booting Zephyr" in line
        if booted and "CPU1 PROBE" in line:
            return line
    return None


def main():
    reboots = int(sys.argv[1]) if len(sys.argv) > 1 else 20
    link = serial.Serial()
    link.port, link.baudrate, link.timeout = PORT, 115200, 0.2
    link.write_timeout = 2  # fails fast if the app does not read its console
    link.dtr, link.rts = False, False
    link.open()
    passed, last = 0, None
    start = time.time()
    with link:
        for i in range(1, reboots + 1):
            link.reset_input_buffer()
            link.write(b"r")
            line = wait_probe(link)
            if line and "CPU1 PROBE OK" in line:
                passed, last = passed + 1, line
            else:
                print(f"reboot {i}: {line or 'no probe line'}")
    print(f"{passed}/{reboots} reboots OK in {time.time() - start:.1f} s; last: {last}")
    return 0 if passed == reboots else 1


if __name__ == "__main__":
    sys.exit(main())
