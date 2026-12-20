#!/usr/bin/env python3
"""Count I2S stream breaks caused by TLS handshakes (dualcore_web_demo).

Runs full handshakes (no session reuse) and aborted ones, where the client sends a
fatal alert while the board is still computing its reply, and counts the
"I2S read failed" lines on the serial console. Run with no browser tab open.

Usage: dualcore_web_demo_tls_audio.py <ip> [connections]
Environment: BOARD_PORT (default /dev/ttyACM0).
"""

import http.client
import os
import socket
import ssl
import sys
import time

import serial

PORT = os.environ.get("BOARD_PORT", "/dev/ttyACM0")
TLS = ssl._create_unverified_context()
# TLS 1.2 record: alert, fatal, unknown_ca.
UNKNOWN_CA_ALERT = bytes([21, 3, 3, 0, 2, 2, 48])


def drain(link, seconds):
    text, end = "", time.time() + seconds
    while time.time() < end:
        text += link.read(4096).decode(errors="replace")
    return text


def full_handshake(ip):
    conn = http.client.HTTPSConnection(ip, context=TLS, timeout=10)
    try:
        conn.request("GET", "/")
        conn.getresponse().read()
    finally:
        conn.close()


def aborted_handshake(ip):
    incoming, outgoing = ssl.MemoryBIO(), ssl.MemoryBIO()
    tls = TLS.wrap_bio(incoming, outgoing)
    try:
        tls.do_handshake()
    except ssl.SSLWantReadError:
        pass
    with socket.create_connection((ip, 443), 10) as sock:
        sock.sendall(outgoing.read())
        sock.recv(200)  # first part of the server flight
        sock.sendall(UNKNOWN_CA_ALERT)


def main():
    ip, count = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 5
    link = serial.Serial()
    link.port, link.baudrate, link.timeout = PORT, 115200, 0.1
    link.open()
    total = 0
    with link:
        drain(link, 2.0)  # old buffered log lines
        for label, connect in (("full", full_handshake), ("aborted", aborted_handshake)):
            log, errors = "", 0
            for _ in range(count):
                try:
                    connect(ip)
                except OSError:
                    errors += 1
                log += drain(link, 1.5)
            breaks = log.count("I2S read failed")
            total += breaks + errors
            print(f"{label}: connections={count} i2s_breaks={breaks} request_errors={errors}")
    print("FAIL tls_audio" if total else "OK   tls_audio")
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main())
