#!/usr/bin/env python3
"""FFT accuracy and cost of dualcore_web_demo with silent, digital input.

Uploads tones as the board song and plays them with the output off, so nothing is
audible. Compares peak, level and spectrum bars, then measures fft_us and the
per-thread CPU load, idle and under HTTP + WebSocket load.

Writes to the board (song buffer, audio settings, restored afterwards): run only
on request.

Usage: dualcore_web_demo_fft_load.py <board-ip> [result.json]
"""

import array
import http.client
import json
import math
import shutil
import ssl
import statistics
import subprocess
import sys
import time
from pathlib import Path

RATE = 48000
TONES_HZ = (100, 250, 440, 1000, 2500, 6000, 10000, 15000)
LOAD_TONE_HZ = 440
SAMPLES = 40
CPU_THREADS = Path(__file__).with_name("cpu_threads.py")
TLS = ssl._create_unverified_context()


def request(ip, path, body=None):
    """One HTTPS request on a new connection; returns the response body."""
    conn = http.client.HTTPSConnection(ip, context=TLS, timeout=15)
    try:
        conn.request("GET" if body is None else "POST", path, body=body)
        rsp = conn.getresponse()
        data = rsp.read()
        if rsp.status != 200:
            raise RuntimeError("%s -> %d" % (path, rsp.status))
        return data
    finally:
        conn.close()


def status(ip):
    return json.loads(request(ip, "/api/status"))


def play_tone(ip, freq):
    """Upload one second of a tone (whole periods, so the loop is seamless) and play it."""
    pcm = array.array("h", (int(0.3 * 32767 * math.sin(2 * math.pi * freq * i / RATE))
                            for i in range(RATE))).tobytes()
    request(ip, "/api/audio/song?mode=begin&name=fftload", b"")
    for off in range(0, len(pcm), 16384):
        mode = "end" if off + 16384 >= len(pcm) else "append"
        request(ip, "/api/audio/song?mode=%s" % mode, pcm[off:off + 16384])
    request(ip, "/api/audio/control?src=2&out=3&mute=0&cmd=play", b"")
    time.sleep(1.5)


def timings(ip):
    """Median and mean of fft_us and pitch_us over SAMPLES status reads."""
    fft, pitch = [], []
    for _ in range(SAMPLES):
        st = status(ip)
        fft.append(st["fft_us"])
        pitch.append(st["pitch_us"])
        time.sleep(0.3)
    return {"fft_med": statistics.median(fft), "fft_avg": round(statistics.mean(fft)),
            "fft_min": min(fft), "pitch_med": statistics.median(pitch)}


def main():
    ip = sys.argv[1]
    before = status(ip)
    result = {"tones": {}}
    worst = 0.0
    try:
        request(ip, "/api/audio/control?out=3", b"")
        for freq in TONES_HZ:
            play_tone(ip, freq)
            st = status(ip)
            peak = st["fft_peak_hz"]
            worst = max(worst, abs(peak - freq) / freq * 100)
            result["tones"][freq] = {"peak": peak, "db": st["fft_db"] / 10,
                                     "bins": st["fft_bins"]}
            print("%6d Hz: peak %6d  level %6.1f dBFS" % (freq, peak, st["fft_db"] / 10))

        play_tone(ip, LOAD_TONE_HZ)
        result["idle"] = timings(ip)
        print("idle:", result["idle"])
        python = shutil.which("py.exe") or sys.executable
        with open(CPU_THREADS, "rb") as script:
            load = subprocess.Popen([python, "-", "load", "get", ip, "30"], stdin=script,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        time.sleep(4)
        result["load"] = timings(ip)
        print("load:", result["load"], load.communicate(timeout=60)[0].strip().splitlines()[-1:])
        cpu = subprocess.run([sys.executable, str(CPU_THREADS), ip, "10"], capture_output=True,
                             text=True, timeout=240)
        result["cpu"] = cpu.stdout
        print(cpu.stdout.strip() or cpu.stderr.strip()[-500:])
    finally:
        request(ip, "/api/audio/control?cmd=stop", b"")
        request(ip, "/api/audio/control?src=%d&out=%d&mute=%d"
                % (before["audio_src"], before["audio_out"], before["audio_muted"]), b"")
    if len(sys.argv) > 2:
        Path(sys.argv[2]).write_text(json.dumps(result))
    ok = worst < 1.0
    print("%s fft_load: worst peak error %.2f%%" % ("OK" if ok else "FAIL", worst))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
