#!/usr/bin/env python3
"""FFT calibration of dualcore_web_demo: play known tones and compare the reported peak.

Writes to peripherals (speaker, song and recording
buffers, volume): run only on request.

Usage: dualcore_web_demo_fft.py <board-ip>
The board plays the tones on its own speaker. Never play test tones on the PC speakers.
"""

import array
import http.client
import io
import json
import math
import ssl
import statistics
import sys
import time

TONES_HZ = (250, 440, 1000, 2500, 4000, 6000, 10000)
RATE = 48000
TLS = ssl._create_unverified_context()


def request(conn, path, body=None):
    conn.request("GET" if body is None else "POST", path, body=body)
    rsp = conn.getresponse()
    data = rsp.read()
    if rsp.status != 200:
        raise RuntimeError(f"{path} -> {rsp.status}")
    return data


def tone(freq, seconds, amplitude):
    return array.array("h", (int(amplitude * 32767 * math.sin(2 * math.pi * freq * i / RATE))
                             for i in range(int(seconds * RATE)))).tobytes()


def main():
    ip = sys.argv[1]
    conn = http.client.HTTPSConnection(ip, context=TLS, timeout=15)
    before = json.loads(request(conn, "/api/status"))
    # At vol=60 the weakest tones (250, 6000, 10000 Hz) reach the mic at about -46 dBFS, next to
    # the -49 dBFS room noise at 110-230 Hz: any louder room sound wins a reading. 85 adds 12 dB.
    request(conn, "/api/audio/control?mute=0&vol=85&out=0", b"")
    worst = 0.0
    try:
        for freq in TONES_HZ:
            pcm = tone(freq, 1.0, 0.3)
            request(conn, "/api/audio/song?mode=begin&name=cal", b"")
            for off in range(0, len(pcm), 16384):
                mode = "end" if off + 16384 >= len(pcm) else "append"
                request(conn, f"/api/audio/song?mode={mode}", pcm[off:off + 16384])
            # While recording, the FFT analyzes the microphone instead of the playback signal.
            request(conn, "/api/audio/control?cmd=rec_start", b"")
            time.sleep(1.0)
            peaks, levels = [], []
            for _ in range(12):
                st = json.loads(request(conn, "/api/status"))
                peaks.append(st["fft_peak_hz"])
                levels.append(st["fft_db"] / 10)
                time.sleep(0.1)
            request(conn, "/api/audio/control?cmd=rec_stop", b"")
            median = statistics.median(peaks)
            error = max(abs(p - freq) for p in peaks)
            worst = max(worst, error / freq * 100)
            print(f"{freq:6d} Hz: median {median:7.0f}  min {min(peaks):6d}  max {max(peaks):6d}"
                  f"  level {statistics.median(levels):6.1f} dBFS")
    finally:
        request(conn, "/api/audio/control?cmd=stop", b"")
        request(conn, f"/api/audio/control?vol={before['audio_volume']}"
                      f"&mute={int(before['audio_muted'])}&src={before['audio_src']}"
                      f"&out={before['audio_out']}", b"")
    print(f"{'OK' if worst < 1.0 else 'FAIL'} fft: worst peak error {worst:.2f}%")
    return 0 if worst < 1.0 else 1


if __name__ == "__main__":
    sys.exit(main())
