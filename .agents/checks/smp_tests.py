#!/usr/bin/env python3
"""Hard-reset the flashed ztest image and wait for its verdict.

Usage: smp_tests.py [timeout_s]      Environment: BOARD_PORT (default /dev/ttyACM0).
"""

import os
import re
import sys
import time

import serial

link = serial.Serial()
link.port = os.environ.get("BOARD_PORT", "/dev/ttyACM0")
link.baudrate, link.timeout = 115200, 0.2
link.dtr, link.rts = False, False
link.open()
with link:
    link.reset_input_buffer()
    link.rts = True
    time.sleep(0.1)
    link.rts = False
    end = time.time() + (float(sys.argv[1]) if len(sys.argv) > 1 else 180)
    lines = []
    while time.time() < end:
        line = link.readline().decode(errors="replace").rstrip()
        if line:
            lines.append(line)
        if "PROJECT EXECUTION" in line:  # ztest provokes fatal errors on purpose
            break

bad = [x for x in lines if re.search(r"FAIL -|Assertion failed|PROJECT EXECUTION FAILED", x)]
passed = sum(x.lstrip().startswith("PASS -") for x in lines)
skipped = sum(x.lstrip().startswith("SKIP -") for x in lines)
ok = any("PROJECT EXECUTION SUCCESSFUL" in x for x in lines)
print("\n".join(lines))
print("\n".join(bad[:5]))
print(f"{'OK' if ok else 'FAIL'}: {passed} passed, {skipped} skipped, {len(bad)} failure lines")
sys.exit(0 if ok else 1)
