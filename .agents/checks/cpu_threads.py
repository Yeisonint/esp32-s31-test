#!/usr/bin/env python3
"""Per-thread CPU share over a time window, from two `kernel thread list` snapshots.

Scenarios: no client, one passive WebSocket (an open browser tab), and that socket
plus back-to-back GET /api/status. Read-only. ISR time is charged to no thread and
shows as "isr/other".

Usage: cpu_threads.py [board-ip] [seconds-per-scenario]
"""

import base64
import os
import re
import shutil
import socket
import ssl
import subprocess
import sys
import threading
import time
from pathlib import Path


def load(mode, ip, seconds):
    """Web client, stdlib only: this file is also piped to the Windows Python on WSL2."""
    tls = ssl._create_unverified_context()
    end = time.monotonic() + seconds
    sock = tls.wrap_socket(socket.create_connection((ip, 443), timeout=10))
    key = base64.b64encode(os.urandom(16)).decode()
    sock.sendall(("GET /ws HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\n"
                  "Connection: Upgrade\r\nSec-WebSocket-Key: %s\r\n"
                  "Sec-WebSocket-Version: 13\r\n\r\n" % (ip, key)).encode())
    stream = sock.makefile("rb")
    if b" 101 " not in stream.readline():
        sys.exit("websocket upgrade refused")
    while stream.readline().strip():
        pass
    gets = [0]

    def get_loop():
        import http.client
        conn = http.client.HTTPSConnection(ip, context=tls, timeout=10)
        while time.monotonic() < end:
            conn.request("GET", "/api/status")
            conn.getresponse().read()
            gets[0] += 1

    if mode == "get":
        threading.Thread(target=get_loop, daemon=True).start()
    count = size = 0
    while time.monotonic() < end:
        head = stream.read(2)
        if len(head) < 2 or head[0] & 0x0F != 1:
            sys.exit("websocket closed by the board after %d messages" % count)
        length = head[1] & 0x7F
        if length >= 126:
            length = int.from_bytes(stream.read(2 if length == 126 else 8), "big")
        stream.read(length)
        count, size = count + 1, size + length
        # Like the page: acknowledge every fifth message or the board stops pushing.
        if count % 5 == 0:
            text, mask = b"a%d" % count, os.urandom(4)
            sock.sendall(bytes([0x81, 0x80 | len(text)]) + mask +
                         bytes(c ^ mask[i % 4] for i, c in enumerate(text)))
    print("client: %.1f msg/s, %.1f kB/s, %.1f GET/s" % (
        count / seconds, size / seconds / 1e3, gets[0] / seconds))


if len(sys.argv) > 1 and sys.argv[1] == "load":
    load(sys.argv[2], sys.argv[3], int(sys.argv[4]))
    sys.exit(0)

sys.path.insert(0, str(Path(__file__).parent))
import dualcore_web_demo_board as board  # noqa: E402

HEAD = re.compile(r"^[ *](0x[0-9a-f]+) ([^\r\n]*)", re.M)
CYCLES = re.compile(r"Total execution cycles: (\d+) \(")


def snapshot():
    """Cycles per thread; retried because the USB console drops text now and then."""
    best = {}
    for _ in range(3):
        text = board.shell(["kernel thread list"])["kernel thread list"]
        now = time.monotonic()
        heads = list(HEAD.finditer(text))
        threads = {}
        for head, following in zip(heads, heads[1:] + [None]):
            block = text[head.end():following.start() if following else len(text)]
            found = CYCLES.findall(block)
            if len(found) == 1:
                threads[(head[1], head[2].strip() or head[1])] = int(found[0])
        if len(threads) > len(best):
            best = threads
        if threads and len(threads) == len(heads) and text.rstrip().endswith("$"):
            return now, threads
    if not best:
        sys.exit("FAIL no thread statistics in the shell output")
    return now, best


def start_client(mode, ip, seconds):
    python = shutil.which("py.exe") or sys.executable
    with open(__file__, "rb") as script:
        return subprocess.Popen([python, "-", "load", mode, ip, str(seconds)], stdin=script,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def measure(label, ip, seconds, mode):
    for attempt in range(3):
        client = start_client(mode, ip, seconds + 6) if mode else None
        time.sleep(4 if mode else 0)
        start, before = snapshot()
        time.sleep(seconds)
        end, after = snapshot()
        note = ""
        if client:
            lines = client.communicate(timeout=30)[0].strip().splitlines()
            note = " [%s]" % (lines[-1].strip() if lines else "no client output")

        # Only threads seen in both snapshots: a truncated listing must not count lifetime cycles.
        delta = {key: after[key] - before[key] for key in after if key in before}
        idle_keys = [key for key in delta if key[1].startswith("idle")]
        # One idle thread per core: under SMP every core adds its own 16 MHz of cycles.
        cores = max(len(idle_keys), 1)
        total = sum(delta.values())
        rate = total / (end - start) / 1e6
        # The cycle counter runs at 16 MHz per core: anything far from it is a corrupted listing.
        if min(delta.values(), default=-1) >= 0 and 10.0 * cores < rate < 17.0 * cores:
            break
    else:
        print("%s: FAIL no consistent snapshot pair%s" % (label, note))
        return

    window = (end - start) * 16e6
    idle = sum(delta[key] for key in idle_keys)
    per_core = ", ".join("%s %.1f%%" % (key[1].replace("idle", "cpu"), 100.0 * (1 - delta[key] / window))
                         for key in sorted(idle_keys, key=lambda k: k[1]))
    # Share of one core (100 = one core fully used), so SMP threads add up to cores * 100.
    shares = sorted(((100.0 * v / window, name) for (_, name), v in delta.items()), reverse=True)
    print("%s%s: busy %.1f%% of %d core(s) (%s) | %d threads | %s" % (
        label, note, 100.0 * (total - idle) / (window * cores) if cores else 0.0, cores,
        per_core or "no idle thread", len(delta),
        ", ".join("%s %.1f" % (n, s) for s, n in shares if s >= 0.5 and not n.startswith("idle"))))


def main():
    ip = sys.argv[1] if len(sys.argv) > 1 else board.board_ip()
    seconds = int(sys.argv[2]) if len(sys.argv) > 2 else 10
    if not ip:
        sys.exit("FAIL no board IP")
    measure("idle", ip, seconds, None)
    measure("websocket", ip, seconds, "ws")
    measure("websocket+get", ip, seconds, "get")


if __name__ == "__main__":
    main()
