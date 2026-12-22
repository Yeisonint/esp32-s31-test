#!/usr/bin/env python3
"""SMP soak: HTTPS load on Wi-Fi and Ethernet, a WebSocket client, BLE audio streaming, sampled telemetry.

Audible: the BLE stream plays a melody on the board speaker. Never opens the serial port (that would reset the
board); everything goes through /api/status. Writes only audio/BLE state. A reset shows as a drop of hp_uptime_ms.
Log: ~/.cache/run-logs/smp_soak.log. Not covered: mbedTLS heap (not exported); psram_used includes the system heap.
Usage: smp_soak.py <ethernet-ip> [minutes=60] [sample_seconds=30]
"""

import atexit
import base64
import json
import os
import shutil
import socket
import ssl
import subprocess
import sys
import threading
import time
import urllib.request

TLS = ssl._create_unverified_context()
LOG = os.path.expanduser("~/.cache/run-logs/smp_soak.log")
GROW_LIMIT = 65536  # allowed psram_used growth after the first 5 min, bytes


def get(url, timeout=10):
    return urllib.request.urlopen(url, context=TLS, timeout=timeout).read()


def status(ip):
    return json.loads(get(f"https://{ip}/api/status"))


def http_load(urls, stop, count):
    """GET one URL in a loop; count[0] = ok, count[1] = errors."""
    def worker(url):
        while not stop.is_set():
            try:
                get(url)
                count[0] += 1
            except OSError:
                count[1] += 1
                time.sleep(1)
    for url in urls:
        threading.Thread(target=worker, args=(url,), daemon=True).start()


def ws_load(ip, stop, count):
    """Passive WebSocket client that acknowledges every fifth message, reconnecting on loss."""
    while not stop.is_set():
        try:
            sock = TLS.wrap_socket(socket.create_connection((ip, 443), timeout=10))
            key = base64.b64encode(os.urandom(16)).decode()
            sock.sendall((f"GET /ws HTTP/1.1\r\nHost: {ip}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                          f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
            stream = sock.makefile("rb")
            if b" 101 " not in stream.readline():
                raise OSError("upgrade refused")
            while stream.readline().strip():
                pass
            sock.settimeout(15)
            n = 0
            while not stop.is_set():
                head = stream.read(2)
                if len(head) < 2:
                    raise OSError("closed")
                length = head[1] & 0x7F
                if length >= 126:
                    length = int.from_bytes(stream.read(2 if length == 126 else 8), "big")
                stream.read(length)
                n += 1
                count[0] += 1
                if n % 5 == 0:
                    text, mask = b"a%d" % n, os.urandom(4)
                    sock.sendall(bytes([0x81, 0x80 | len(text)]) + mask +
                                 bytes(c ^ mask[i % 4] for i, c in enumerate(text)))
        except OSError:
            count[1] += 1
            time.sleep(2)


def ble_load(stop, count, sender, lock):
    """Stream the BLE test melody from the Windows host in 5 min runs, reconnecting between runs.

    sender[0] is the running client, for ble_stop(); it would otherwise keep playing after the soak.
    """
    python = shutil.which("py.exe")
    if python is None:
        sys.exit("FAIL py.exe not found: BLE client runs on the Windows host")
    while not stop.is_set():
        with open("scripts/ble_send_audio.py", "rb") as script, lock:
            if stop.is_set():
                break
            sender[0] = subprocess.Popen([python, "-", "--duration", "300"], stdin=script,
                                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        failed = sender[0].wait() != 0
        if stop.is_set():
            break
        count[failed] += 1
        if failed:
            time.sleep(5)


def ble_stop(stop, sender, lock):
    """Stop the load threads and kill the BLE client; killing py.exe also ends its Windows process."""
    stop.set()
    with lock:
        if sender[0] is not None:
            sender[0].kill()
            sender[0].wait()


def main():
    eth = sys.argv[1]
    minutes = float(sys.argv[2]) if len(sys.argv) > 2 else 60
    step = int(sys.argv[3]) if len(sys.argv) > 3 else 30
    first = status(eth)
    wifi = first.get("wifi_ip", "")
    if not wifi:
        sys.exit("FAIL no Wi-Fi IP in /api/status")
    if os.environ.get("SOAK_ANY_BUILD") != "1" and not first.get("smp_supported"):
        sys.exit("FAIL board is not running the SMP build")
    stop = threading.Event()
    http_n, ws_n, ble_n = [0, 0], [0, 0], [0, 0]
    http_load([f"https://{wifi}/api/status", f"https://{wifi}/docs", f"https://{eth}/api/status"], stop, http_n)
    threading.Thread(target=ws_load, args=(eth, stop, ws_n), daemon=True).start()
    sender, lock = [None], threading.Lock()
    atexit.register(ble_stop, stop, sender, lock)
    threading.Thread(target=ble_load, args=(stop, ble_n, sender, lock), daemon=True).start()

    problems, samples, misses = [], [], 0
    base = None
    end = time.time() + minutes * 60
    with open(LOG, "w") as log:
        while time.time() < end:
            time.sleep(step)
            try:
                st = status(eth)
                misses = 0
            except OSError as e:
                misses += 1
                log.write(f"{time.strftime('%H:%M:%S')} status failed: {e}\n")
                if misses >= 3:
                    problems.append("board unreachable for 3 samples")
                    break
                continue
            if samples and st["hp_uptime_ms"] < samples[-1]["hp_uptime_ms"]:
                problems.append(f"RESET at {time.strftime('%H:%M:%S')}")
                break
            samples.append(st)
            base = base or st
            log.write(f"{time.strftime('%H:%M:%S')} up={st['hp_uptime_ms'] // 1000}s load={st['cpu0_load_pct'] / 10:.1f}% "
                      f"psram={st['psram_used_bytes']} sram={st['sram_used_bytes']} rx_err={st['audio_rx_err']} "
                      f"tx_err={st['audio_tx_err']} bt={st['bt_connected']} play={st['audio_playing']} "
                      f"http={http_n} ws={ws_n} ble={ble_n}\n")
            log.flush()
    ble_stop(stop, sender, lock)
    if not samples:
        sys.exit("FAIL no telemetry sample")
    last = samples[-1]
    warm = [s for s in samples if s["hp_uptime_ms"] - samples[0]["hp_uptime_ms"] >= 300000] or samples[-1:]
    grow = last["psram_used_bytes"] - warm[0]["psram_used_bytes"]
    errs = [last[k] - base[k] for k in ("audio_rx_err", "audio_tx_err")]
    bt = 100 * sum(1 for s in samples if s["bt_connected"]) // len(samples)
    play = 100 * sum(1 for s in samples if s["audio_playing"]) // len(samples)
    if errs != [0, 0]:
        problems.append(f"audio errors rx/tx +{errs}")
    if grow > GROW_LIMIT:
        problems.append(f"psram_used grew {grow} B after 5 min")
    if last["sram_used_bytes"] != base["sram_used_bytes"]:
        problems.append("sram_used changed")
    if http_n[1] > http_n[0] // 50:
        problems.append(f"http errors {http_n[1]} of {sum(http_n)}")
    if ws_n[1] > 3:
        problems.append(f"websocket dropped {ws_n[1]} times")
    if bt < 50:
        problems.append(f"BLE connected in only {bt}% of samples")
    span = (last["hp_uptime_ms"] - samples[0]["hp_uptime_ms"]) / 60000
    print(f"{'FAIL' if problems else 'OK'}: soak {span:.0f} min, {len(samples)} samples; http ok/err={http_n[0]}/{http_n[1]}; "
          f"ws msgs/drops={ws_n[0]}/{ws_n[1]}; ble runs ok/err={ble_n[0]}/{ble_n[1]}, connected {bt}%, playing {play}%; "
          f"audio err rx/tx +{errs}; psram growth {grow} B; load {last['cpu0_load_pct'] / 10:.1f}%; "
          f"{'; '.join(problems) or 'no resets'}; log {LOG}")
    sys.exit(1 if problems else 0)


main()
