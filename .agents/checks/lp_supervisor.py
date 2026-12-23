#!/usr/bin/env python3
"""LP supervisor test on the board over USB serial.

Forces boot hangs (before and after main()) and a hang of the main loop and of each HP CPU (CPU1 on SMP builds) with the "lp hang" shell command and
expects the LP core to reset the board each time, then idles the chip in ROM
download mode, where the LP core must not reset it. No flash writes.
"""
import re
import subprocess
import sys
import time

from heap_usage import PORT, attach_usb, shell

STATE_ADDR = 0x2e007b00
RESETS_OFFSET = 116  # struct lp_state (ipc_shared.h)
TICKS_OFFSET = 60
SOURCES = {"main": 0x1, "cpu0": 0x2, "cpu1": 0x4}
failed = []


def check(ok, what):
    print(f"{'ok  ' if ok else 'FAIL'} {what}")
    if not ok:
        failed.append(what)


def status():
    """Return the fields of "lp status", or None while the board does not answer."""
    text = shell("lp status", 2)
    found = re.search(r"ticks=(\d+) expected=0x(\w+) resets=(\d+)", text)
    if not found:
        return None
    ticks, expected, resets = found.groups()
    fault = re.search(r"hang #%s: ([^\r\n]+)" % resets, text)
    fault = fault.group(1) if fault else ""
    who = fault.split(" ")[0].split("+")
    return {"ticks": int(ticks), "expected": int(expected, 16), "resets": int(resets),
            "reason": sum(SOURCES.get(n, 0) for n in who), "fault": fault}


def wait_status(seconds, ready=lambda s: True):
    end = time.time() + seconds
    while time.time() < end:
        try:
            now = status()
        except OSError:  # the USB port drops while the board resets
            now = None
        if now and ready(now):
            return now
        time.sleep(1)
    return None


def esptool(before, after, *cmd):
    attach_usb()
    out = subprocess.run([sys.executable, "-m", "esptool", "--port", PORT, "--before", before,
                          "--after", after, *cmd], capture_output=True, text=True, timeout=60,
                         check=True)
    return out.stdout


def read_word(offset):
    out = esptool("no-reset", "no-reset", "read-mem", hex(STATE_ADDR + offset))
    return int(re.findall(r"= (0x[0-9a-fA-F]+)", out)[-1], 16)


def main():
    first = wait_status(60)
    if not first:
        raise SystemExit("no answer to 'lp status'")
    time.sleep(10)
    second = wait_status(10)
    check(second and 8 <= second["ticks"] - first["ticks"] <= 20, "LP wakes about once per second")
    mask = second["expected"] if second else 0
    check(mask in (0x3, 0x7) and second["resets"] == first["resets"],
          f"HP sources monitored (mask 0x{mask:x}), no reset while running")

    for name in sys.argv[1:] or [n for n, bit in SOURCES.items() if mask & bit]:
        before = wait_status(90, lambda s: s["expected"] == mask)
        if not before:
            check(False, f"board not ready before hanging {name}")
            break
        start = time.time()
        shell(f"lp hang {name}", 2)
        after = wait_status(90, lambda s: s["resets"] > before["resets"])
        check(after and after["resets"] == before["resets"] + 1
              and after["reason"] & SOURCES[name],
              f"{name} hang: reset and counted after {time.time() - start:.0f} s, "
              f"logged: {after['fault'] if after else '-'}")

    before = wait_status(90, lambda s: s["expected"] == mask)
    if before:
        start = time.time()
        shell("lp hang boot", 2)
        shell("lp hang main", 2)  # first reset; the boot after it hangs
        after = wait_status(180, lambda s: s["resets"] >= before["resets"] + 2)
        check(after and "(boot)" in after["fault"],
              f"boot hang: reset and logged after {time.time() - start:.0f} s")
    else:
        check(False, "board not ready before the boot hang test")

    before = wait_status(90, lambda s: s["expected"] == mask)
    if before:
        start = time.time()
        shell("lp hang early", 2)
        shell("lp hang main", 2)  # first reset; the boot after it hangs before main()
        time.sleep(30)  # past the first reset, inside the early hang
        after = wait_status(120, lambda s: s["expected"] == mask
                            and s["resets"] > before["resets"])
        took = time.time() - start
        check(after and took > 40 and after["resets"] == before["resets"] + 1,
              f"hang before main(): board back after {took:.0f} s")
    else:
        check(False, "board not ready before the hang before main() test")

    before = wait_status(90, lambda s: s["expected"] == mask)
    if before:
        esptool("default-reset", "no-reset", "chip-id")
        ticks = read_word(TICKS_OFFSET)
        time.sleep(40)
        moved = read_word(TICKS_OFFSET) - ticks
        resets = read_word(RESETS_OFFSET)
        print(f"     download mode: LP ticks moved {moved} in 40 s")
        check(resets == before["resets"], "no LP reset while idle in download mode")
        esptool("default-reset", "watchdog-reset", "chip-id")
        check(wait_status(60) is not None, "board boots again")
    else:
        check(False, "board not ready before the download mode test")

    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
