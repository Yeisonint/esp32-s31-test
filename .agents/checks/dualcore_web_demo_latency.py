#!/usr/bin/env python3
"""Latency and frame-rate measurement of dualcore_web_demo (stdlib only, about 30 s).

Read-only by default: GET /api/status timing, WebSocket /ws push rate, ping round trip,
LVGL fps and CPU0 load. With --write it also measures control-to-push round trips by
changing the TFT message, and restores the original message afterwards.

Usage: dualcore_web_demo_latency.py <board-ip> [--seconds N] [--write]
       py.exe - <board-ip> < .agents/checks/dualcore_web_demo_latency.py
"""

import argparse
import base64
import json
import os
import socket
import ssl
import statistics
import struct
import sys
import time
import urllib.request


# The board certificate is self-signed.
TLS = ssl._create_unverified_context()


class WebSocket:
    """Minimal RFC 6455 client for text messages."""

    def __init__(self, host):
        raw = socket.create_connection((host, 443), timeout=5)
        raw.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock = TLS.wrap_socket(raw)
        key = base64.b64encode(os.urandom(16)).decode()
        self.sock.sendall(("GET /ws HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\n"
                           "Connection: Upgrade\r\nSec-WebSocket-Key: %s\r\n"
                           "Sec-WebSocket-Version: 13\r\n\r\n" % (host, key)).encode())
        self.buf = b""
        while b"\r\n\r\n" not in self.buf:
            self._fill()
        head, self.buf = self.buf.split(b"\r\n\r\n", 1)
        if b" 101 " not in head.split(b"\r\n")[0]:
            raise OSError("upgrade refused: %s" % head.split(b"\r\n")[0].decode())
        self.count = 0
        self.size = 0

    def _fill(self):
        data = self.sock.recv(4096)
        if not data:
            raise OSError("connection closed by the board")
        self.buf += data

    def _take(self, size):
        while len(self.buf) < size:
            self._fill()
        data, self.buf = self.buf[:size], self.buf[size:]
        return data

    def send(self, text, opcode=1):
        data, mask = text.encode(), os.urandom(4)
        head = bytes([0x80 | opcode, 0x80 | len(data)])  # messages here are < 126 B
        self.sock.sendall(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def recv(self):
        """Return the next message as a dict and acknowledge every fifth one."""
        first, second = self._take(2)
        size = second & 0x7F
        if size == 126:
            size = struct.unpack(">H", self._take(2))[0]
        elif size == 127:
            size = struct.unpack(">Q", self._take(8))[0]
        data = self._take(size)
        if first & 0x0F != 1:
            raise OSError("unexpected opcode %d" % (first & 0x0F))
        self.count += 1
        self.size += size
        if self.count % 5 == 0:
            self.send("a%d" % self.count)
        return json.loads(data)


def summary(values):
    """Format median and 90th percentile of a list of milliseconds."""
    if not values:
        return "n/a"
    ordered = sorted(values)
    return "%.0f/%.0f" % (statistics.median(ordered), ordered[int(len(ordered) * 0.9)])


def http(ip, path, body=None):
    with urllib.request.urlopen("https://%s%s" % (ip, path), data=body, timeout=5,
                                context=TLS) as rsp:
        return rsp.read()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("ip")
    parser.add_argument("--seconds", type=float, default=20.0)
    parser.add_argument("--write", action="store_true", help="also time TFT message round trips")
    args = parser.parse_args()

    gets = []
    for _ in range(20):
        start = time.perf_counter()
        http(args.ip, "/api/status")
        gets.append((time.perf_counter() - start) * 1000)

    ws = WebSocket(args.ip)
    state = ws.recv()
    fps, cpu, gaps, pings = [], [], [], []
    begin = last = time.perf_counter()
    count0, size0 = ws.count, ws.size
    ping_at, next_ping = None, begin
    while last - begin < args.seconds:
        if ping_at is None and last >= next_ping:
            ping_at = time.perf_counter()
            ws.send("ping")
        msg = ws.recv()
        now = time.perf_counter()
        if "pong" in msg:
            if ping_at is not None:
                pings.append((now - ping_at) * 1000)
            ping_at, next_ping = None, now + 0.5
        else:
            gaps.append((now - last) * 1000)
            if "fps" in msg:
                fps.append(msg["fps"])
                cpu.append(msg["cpu0_load_pct"] / 10)
        last = now
    elapsed = last - begin
    rate = (ws.count - count0 - len(pings)) / elapsed
    kbps = (ws.size - size0) / elapsed / 1000

    trips = []
    if args.write:
        original = state["tft_msg"]
        try:
            for i in range(10):
                text = "latency %d %d" % (os.getpid(), i)
                time.sleep(0.2)
                # drain what was queued while sleeping
                ws.sock.settimeout(0.01)
                try:
                    while True:
                        ws.recv()
                except socket.timeout:
                    pass
                ws.sock.settimeout(5)
                start = time.perf_counter()
                ws.send("/api/tft/text\n" + text)
                while ws.recv().get("tft_msg") != text:
                    if time.perf_counter() - start > 3:
                        raise OSError("command not reflected within 3 s")
                trips.append((time.perf_counter() - start) * 1000)
        finally:
            http(args.ip, "/api/tft/text", original.encode())

    print("ms as median/p90 | GET /api/status %s | ws %.1f msg/s %.1f kB/s gap %s | ping %s"
          "%s | fps %s | cpu0 %s%%" % (
              summary(gets), rate, kbps, summary(gaps), summary(pings),
              " | control->push %s" % summary(trips) if args.write else "",
              "%.0f (%d-%d)" % (statistics.mean(fps), min(fps), max(fps)) if fps else "n/a",
              "%.1f" % statistics.mean(cpu) if cpu else "n/a"))
    return 0 if rate > 5 and pings else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError) as err:
        print("FAIL latency: %s: %s" % (type(err).__name__, err))
        sys.exit(1)
