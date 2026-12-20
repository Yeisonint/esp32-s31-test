#!/usr/bin/env python3
"""On-board verification of dualcore_web_demo: serial shell, web API, audio loopback and BLE.

Writes to peripherals (LED, OLED, TFT, speaker, microphone recording): run only on request.
Prints one summary line per area; exit status 1 if any assertion fails.

Usage: dualcore_web_demo_board.py ip                      print the board IP (from the shell)
       dualcore_web_demo_board.py shell|web|audio|ble [ip]
Environment: BOARD_PORT (default /dev/ttyACM0).
"""

import array
import http.client as http_client
import io
import json
import math
import os
import re
import subprocess
import ssl
import sys
import time
import wave

PORT = os.environ.get("BOARD_PORT", "/dev/ttyACM0")
ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)
    return ok


def shell(commands):
    import serial

    link = serial.Serial()
    link.port, link.baudrate, link.timeout = PORT, 115200, 0.1
    link.open()
    out = {}
    with link:
        for cmd in commands:
            link.reset_input_buffer()
            link.write((cmd + "\r").encode())
            text, quiet, end = "", 0, time.time() + 8
            while time.time() < end and quiet < 6:
                data = link.read(4096).decode(errors="replace")
                text += data
                quiet = 0 if data else quiet + 1
            out[cmd] = ANSI.sub("", text)
    return out


# The board certificate is self-signed.
TLS = ssl._create_unverified_context()


def board_ip():
    text = shell(["net iface"])["net iface"]
    found = [a for a in re.findall(r"\b(?:\d{1,3}\.){3}\d{1,3}\b", text)
             if not a.startswith(("127.", "255.", "0.", "224."))]
    return found[0] if found else None


# One kept-alive connection, like a browser: every TLS handshake costs the board ~0.6 s.
_conn = None


def http(ip, path, data=None, headers=None):
    global _conn
    for attempt in range(2):
        if _conn is None:
            _conn = http_client.HTTPSConnection(ip, context=TLS, timeout=10)
        try:
            _conn.request("GET" if data is None else "POST", path, body=data,
                          headers=headers or {})
            rsp = _conn.getresponse()
            return rsp.status, rsp.headers, rsp.read()
        except (OSError, http_client.HTTPException):
            _conn.close()
            _conn = None
            if attempt:
                raise


def status(ip):
    return json.loads(http(ip, "/api/status")[2])


def post(ip, path, body=b""):
    return http(ip, path, body)[0]


def run_shell(_ip):
    out = shell(["help", "device list", "net iface", "i2c scan i2c@0"])
    groups = [g for g in ("device", "gpio", "i2c", "net", "spi") if re.search(rf"^\s*{g}\b", out["help"], re.M)]
    check(len(groups) == 5, f"help lists {groups}")
    devices = out["device list"].count("(READY)")
    broken = re.findall(r"- (\S+) \(DISABLED\)", out["device list"])
    check(devices > 0, "device list empty")
    ip = board_ip()
    check(ip, "no IPv4 address")
    return f"commands={','.join(groups)} devices_ready={devices} not_ready={broken or 0} ip={ip}"


def run_web(ip):
    code, headers, page = http(ip, "/", headers={"Accept-Encoding": "gzip"})
    check(code == 200 and page[:2] == b"\x1f\x8b", f"/ -> {code}")
    cached = http(ip, "/", headers={"If-None-Match": headers.get("ETag", "")})[0]
    check(cached == 304, f"etag -> {cached}")
    docs = http(ip, "/docs")[0]
    check(docs == 200, f"/docs -> {docs}")
    check(http(ip, "/nope")[0] == 404, "404 route")
    first = status(ip)
    for key in ("link_up", "tft_ready", "oled_ready", "touch_ready", "audio_ready", "bt_ready", "led_ready"):
        check(first.get(key) is True, f"{key}={first.get(key)}")
    check(post(ip, "/api/tft/text", b"check") == 200, "tft text")
    check(status(ip)["tft_msg"] == "check", "tft_msg readback")
    check(post(ip, "/api/oled/text", b"check") == 200, "oled text")
    check(status(ip)["oled_custom_mode"], "oled custom mode")
    post(ip, "/api/oled/reset")
    check(not status(ip)["oled_custom_mode"], "oled reset")
    post(ip, "/api/tft/text")
    try:
        post(ip, "/api/led/set?mode=1&r=0&g=0&b=255&bright=20")
        led = status(ip)
        check((led["led_mode"], led["led_b"], led["led_brightness"]) == (1, 255, 20), "led readback")
    finally:
        post(ip, "/api/led/set?mode={led_mode}&r={led_r}&g={led_g}&b={led_b}&bright={led_brightness}".format(**first))
    pings = status(ip)["ping_ok"]
    post(ip, "/api/eth/ping")
    time.sleep(2.5)  # the LP heartbeat is 1 Hz
    last = status(ip)
    check(last["ping_ok"] > pings, "gateway ping")
    check(last["lp_heartbeats"] > first["lp_heartbeats"] and not last["lp_wdt_alert"], "LP heartbeat")
    return (f"led_before={first['led_mode']} rtt={last['last_rtt_ms']}ms cpu={last['cpu0_load_pct'] / 10:.1f}% "
            f"fps={last['fps']} lp_hb={last['lp_heartbeats']} speed={last['speed']}")


def tone_level_db(samples, rate, freq):
    coeff = 2 * math.cos(2 * math.pi * freq / rate)
    s1 = s2 = 0.0
    for x in samples:
        s1, s2 = x + coeff * s1 - s2, s1
    return 10 * math.log10(max(s1 * s1 + s2 * s2 - coeff * s1 * s2, 1e-9))


def run_audio(ip):
    before = status(ip)
    tone = array.array("h", (int(12000 * math.sin(2 * math.pi * 440 * i / 48000)) for i in range(48000 * 4)))
    try:
        post(ip, "/api/audio/control?out=0&mute=0&vol=60")
        check(post(ip, "/api/audio/song?mode=begin&name=check.pcm") == 200, "song begin")
        for pos in range(0, len(tone), 24000):
            post(ip, "/api/audio/song?mode=append", tone[pos:pos + 24000].tobytes())
        post(ip, "/api/audio/song?mode=end")
        check(status(ip)["song_samples"] == len(tone), "song length")
        post(ip, "/api/audio/control?cmd=rec_start")
        time.sleep(1.5)
        live = status(ip)
        post(ip, "/api/audio/control?cmd=rec_stop")
        check(live["audio_playing"], "not playing")
        check(abs(live["fft_peak_hz"] - 440) <= 50, f"fft_peak={live['fft_peak_hz']}")
        check(abs(live["pitch_hz"] - 440) <= 10, f"pitch={live['pitch_hz']}")
        post(ip, "/api/audio/control?cmd=stop")
        with wave.open(io.BytesIO(http(ip, "/api/audio/recording.wav")[2])) as wav:
            rate = wav.getframerate()
            mic = array.array("h", wav.readframes(wav.getnframes()))
        check(len(mic) > rate, f"recording {len(mic)} samples")
        part = mic[len(mic) // 4:len(mic) // 4 + rate // 2]
        margin = tone_level_db(part, rate, 440) - max(tone_level_db(part, rate, f) for f in (310, 620, 1000, 2000))
        check(margin > 15, f"mic tone margin {margin:.0f} dB")
        check(post(ip, "/api/audio/stream?autoplay=1", tone[:24000].tobytes()) == 200, "stream")
        post(ip, "/api/audio/control?cmd=stop")
        after = status(ip)
        errors = [after[k] - before[k] for k in ("audio_rx_err", "audio_tx_err")]
        check(errors == [0, 0], f"audio errors rx/tx +{errors}")
    finally:
        post(ip, "/api/audio/control?vol={audio_volume}&out={audio_out}&src={audio_src}&mute={m}".format(
            m=int(before["audio_muted"]), **before))
    return (f"fft_peak={live['fft_peak_hz']}Hz pitch={live['pitch_hz']}Hz rec={len(mic) / rate:.1f}s "
            f"mic_440Hz_margin={margin:.0f}dB errors={errors}")


def run_ble(ip):
    before = status(ip)
    post(ip, "/api/bt/scan")
    time.sleep(6)
    seen = len(status(ip)["bt_devs"])
    check(seen > 0, "board scan found nothing")
    with open("scripts/ble_send_audio.py", "rb") as script:
        host = subprocess.run(["py.exe", "-", "--duration", "2"], stdin=script, capture_output=True,
                              text=True, errors="replace", timeout=60)
    print(host.stdout + host.stderr)
    time.sleep(1)
    after = status(ip)
    pkts = after["bt_rx_pkts"] - before["bt_rx_pkts"]
    rx = after["bt_rx_bytes"] - before["bt_rx_bytes"]
    check(host.returncode == 0, f"host client exit {host.returncode}")
    check(rx >= 30000, f"board got {rx} of 32000 B")
    post(ip, "/api/audio/control?cmd=stop&src={audio_src}".format(**before))
    return f"board_scan={seen} devices  host->board={pkts} pkts {rx}/32000 B"


def main():
    mode = sys.argv[1]
    if mode == "ip":
        ip = board_ip()
        print(ip or "")
        return 0 if ip else 1
    ip = sys.argv[2] if len(sys.argv) > 2 else None
    try:
        summary = {"shell": run_shell, "web": run_web, "audio": run_audio, "ble": run_ble}[mode](ip)
    except Exception as err:  # report as one line instead of a traceback
        failures.append(f"{type(err).__name__}: {err}")
        summary = ""
    if failures:
        print(f"FAIL {mode}: {'; '.join(failures)} | {summary}")
        return 1
    print(f"{summary}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
