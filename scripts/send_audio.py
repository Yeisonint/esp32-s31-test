#!/usr/bin/env python3
"""Convert any audio/video file (or an ffmpeg synthesized signal) to board PCM and send it.

The ESP32-S31 board plays raw PCM: signed 16-bit little-endian, mono, 48000 Hz, no header.
Two transfer modes over plain HTTP:

* ``song``:   upload into PSRAM (max 2,097,152 samples, about 43.69 s) via /api/audio/song.
* ``stream``: paced live push into the playback ring via /api/audio/stream.

Requires the ``ffmpeg`` binary on PATH. Python standard library only.
"""

import argparse
import http.client
import json
import shutil
import ssl
import subprocess
import sys
import time
import urllib.parse

SAMPLE_RATE = 48000
MAX_SONG_SAMPLES = 2097152
SONG_CHUNK = 32768
STREAM_CHUNK = 24000  # 0.25 s
BUF_LOW_MS = 500
BUF_HIGH_MS = 1500
REALTIME_LIMIT = 1.2
HTTP_TIMEOUT = 10
STATUS_EVERY = 5.0


def fail(msg):
    """Print an error to stderr and exit with status 1.

    :param msg: Error text without the ``error:`` prefix.
    """
    print("error: " + msg, file=sys.stderr)
    sys.exit(1)


def limit_t(args, duration):
    """Return the ffmpeg ``-t`` value, capped in song mode to one sample past the maximum.

    The extra sample lets the caller detect that the source was really longer.

    :param args: Parsed argparse namespace.
    :param duration: Requested duration in seconds (0 means unlimited).
    :return: Duration in seconds, or 0 when no limit applies.
    """
    if args.mode != "song":
        return duration
    cap = (MAX_SONG_SAMPLES + 1) / SAMPLE_RATE
    return min(duration, cap) if duration else cap


def build_ffmpeg_cmd(args):
    """Build the ffmpeg command line from parsed CLI arguments.

    :param args: Parsed argparse namespace.
    :return: Command as a list of strings writing s16le PCM to stdout.
    """
    cmd = ["ffmpeg", "-hide_banner", "-loglevel", "error"]
    if args.synth:
        dur = args.duration if args.duration else 5.0
        if args.synth == "tone":
            src = "sine=frequency=%g:sample_rate=%d" % (args.freq, SAMPLE_RATE)
        elif args.synth == "sweep":
            src = ("aevalsrc=0.5*sin(2*PI*(100+(7900/2/%g)*t)*t):s=%d:d=%g"
                   % (dur, SAMPLE_RATE, dur))
        else:
            src = "anoisesrc=color=pink:amplitude=0.3:sample_rate=%d" % SAMPLE_RATE
        cmd += ["-f", "lavfi", "-i", src, "-t", "%.6f" % limit_t(args, dur)]
    else:
        if args.start:
            cmd += ["-ss", "%g" % args.start]
        cmd += ["-i", args.input]
        t = limit_t(args, args.duration)
        if t:
            cmd += ["-t", "%.6f" % t]
    filters = ["highpass=f=150"]
    if not args.no_normalize:
        filters.append("loudnorm=I=-16:TP=-1.5:LRA=11")
    if args.gain_db:
        filters.append("volume=%gdB" % args.gain_db)
    cmd += ["-vn", "-ac", "1", "-ar", str(SAMPLE_RATE), "-af", ",".join(filters),
            "-f", "s16le", "-"]
    return cmd


def decode(args):
    """Run ffmpeg and return the decoded PCM bytes.

    :param args: Parsed argparse namespace.
    :return: Raw s16le mono 48 kHz PCM (even length).
    """
    proc = subprocess.run(build_ffmpeg_cmd(args), stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE)
    if proc.returncode != 0:
        fail("ffmpeg failed: " + proc.stderr.decode(errors="replace").strip())
    pcm = proc.stdout
    if len(pcm) % 2:
        pcm = pcm[:-1]
    if not pcm:
        fail("ffmpeg produced no audio")
    return pcm


# The board certificate is self-signed.
TLS = ssl._create_unverified_context()
_conn = None


def http_request(host, method, path, body=None):
    """Perform one HTTPS request on the persistent connection, retrying once on failure.

    :param host: Board host, optionally ``host:port``.
    :param method: HTTP method.
    :param path: Request path including query string.
    :param body: Optional request body bytes.
    :return: Response body bytes.
    """
    global _conn
    last = None
    for _ in range(2):
        # One persistent connection: a TLS handshake per chunk would break streaming.
        if _conn is None:
            _conn = http.client.HTTPSConnection(host, timeout=HTTP_TIMEOUT, context=TLS)
        try:
            headers = {}
            if body is not None:
                headers["Content-Type"] = "application/octet-stream"
                headers["Content-Length"] = str(len(body))
            _conn.request(method, path, body=body, headers=headers)
            resp = _conn.getresponse()
            data = resp.read()
            if resp.status >= 400:
                raise OSError("HTTP %d %s" % (resp.status, resp.reason))
            return data
        except (OSError, http.client.HTTPException) as exc:
            last = exc
            _conn.close()
            _conn = None
            time.sleep(0.3)
    fail("request %s %s failed: %s" % (method, path.split("?")[0], last))


def send_song(host, pcm, name):
    """Upload PCM as a song into board PSRAM using begin/append/end chunks.

    :param host: Board host.
    :param pcm: PCM bytes (already limited to the song maximum).
    :param name: Song name shown on the board.
    """
    chunks = [pcm[i:i + SONG_CHUNK] for i in range(0, len(pcm), SONG_CHUNK)]
    quoted = urllib.parse.quote(name)
    t0 = time.time()
    for idx, chunk in enumerate(chunks):
        if idx == 0:
            mode = "begin"
        elif idx == len(chunks) - 1:
            mode = "end"
        else:
            mode = "append"
        if len(chunks) == 1:
            # Single chunk: begin then end with an empty body.
            http_request(host, "POST", "/api/audio/song?mode=begin&name=" + quoted, chunk)
            http_request(host, "POST", "/api/audio/song?mode=end&name=" + quoted, b"")
            continue
        http_request(host, "POST", "/api/audio/song?mode=%s&name=%s" % (mode, quoted), chunk)
    print("sent %.1f KB in %.1f s (song '%s')" % (len(pcm) / 1024, time.time() - t0, name))


def buffered_ms(host):
    """Query the board stream buffer fill level.

    :param host: Board host.
    :return: Buffered milliseconds, or None if unavailable.
    """
    try:
        data = http_request(host, "GET", "/api/status")
        return float(json.loads(data).get("stream_buffered_ms"))
    except (ValueError, TypeError):
        return None


def send_stream(host, args):
    """Stream ffmpeg output incrementally to the live ring, paced by buffer level and wall clock.

    ffmpeg is terminated on Ctrl+C or error. With ``--save-pcm`` the streamed PCM is also saved.

    :param host: Board host.
    :param args: Parsed argparse namespace.
    """
    out = None
    if args.save_pcm:
        try:
            out = open(args.save_pcm, "wb")
        except OSError as exc:
            fail("cannot write %s: %s" % (args.save_pcm, exc))
    proc = subprocess.Popen(build_ffmpeg_cmd(args), stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL)
    t0 = time.time()
    last_status = t0
    sent = 0
    n = 0
    try:
        while True:
            chunk = proc.stdout.read(STREAM_CHUNK)
            if len(chunk) % 2:
                chunk += proc.stdout.read(1)
            if not chunk:
                break
            path = "/api/audio/stream" + ("?autoplay=1" if n == 0 else "")
            http_request(host, "POST", path, chunk)
            if out:
                out.write(chunk)
            sent += len(chunk)
            n += 1
            # Never exceed REALTIME_LIMIT x real time.
            audio_s = sent / 2 / SAMPLE_RATE
            ahead = audio_s / REALTIME_LIMIT - (time.time() - t0)
            if ahead > 0:
                time.sleep(ahead)
            if n % 4 == 0:
                level = buffered_ms(host)
                while level is not None and level > BUF_HIGH_MS:
                    time.sleep(0.25)
                    level = buffered_ms(host)
            if time.time() - last_status >= STATUS_EVERY:
                last_status = time.time()
                print("streaming %.1f s" % audio_s)
    except KeyboardInterrupt:
        print("stream interrupted after %.1f s" % (sent / 2 / SAMPLE_RATE))
        return
    finally:
        if proc.poll() is None:
            proc.terminate()
        proc.wait()
        proc.stdout.close()
        if out:
            out.close()
    if proc.returncode not in (0, None) and sent == 0:
        fail("ffmpeg failed to decode input")
    print("stream finished: %.1f KB in %.1f s" % (sent / 1024, time.time() - t0))


def main():
    """Parse arguments, decode audio with ffmpeg, and send or save it."""
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("input", nargs="?", help="audio/video file (anything ffmpeg decodes)")
    ap.add_argument("--host", default="192.168.1.100", help="board host (default %(default)s)")
    ap.add_argument("--mode", choices=["song", "stream"], default="song")
    ap.add_argument("--start", type=float, default=0.0, help="start offset in seconds")
    ap.add_argument("--duration", type=float, default=0.0, help="duration in seconds")
    ap.add_argument("--name", help="song name (default: input file name)")
    ap.add_argument("--synth", choices=["tone", "sweep", "noise"], help="synthesize a test signal")
    ap.add_argument("--freq", type=float, default=440.0, help="tone frequency in Hz")
    ap.add_argument("--gain-db", type=float, default=0.0, help="extra gain in dB")
    ap.add_argument("--no-normalize", action="store_true", help="skip loudnorm")
    ap.add_argument("--save-pcm", metavar="PATH", help="also write raw PCM to PATH")
    ap.add_argument("--dry-run", action="store_true", help="decode and report only")
    args = ap.parse_args()

    if not args.synth and not args.input:
        ap.error("provide INPUT or --synth")
    if args.synth and args.input:
        ap.error("INPUT and --synth are mutually exclusive")
    if not shutil.which("ffmpeg"):
        fail("ffmpeg not found in PATH; install it (e.g. sudo apt install ffmpeg)")

    if args.mode == "stream" and not args.dry_run:
        send_stream(args.host, args)
        return

    pcm = decode(args)
    samples = len(pcm) // 2
    print("decoded %d samples (%.2f s)" % (samples, samples / SAMPLE_RATE))

    if args.mode == "song" and samples > MAX_SONG_SAMPLES:
        print("warning: truncated to %d samples (43.69 s); use --start/--duration or --mode stream"
              % MAX_SONG_SAMPLES)
        pcm = pcm[:MAX_SONG_SAMPLES * 2]

    if args.save_pcm:
        try:
            with open(args.save_pcm, "wb") as fh:
                fh.write(pcm)
        except OSError as exc:
            fail("cannot write %s: %s" % (args.save_pcm, exc))
        print("saved PCM to " + args.save_pcm)

    if args.dry_run:
        return

    name = args.name or (args.input.rsplit("/", 1)[-1] if args.input else args.synth)
    send_song(args.host, pcm, name[:48])


if __name__ == "__main__":
    main()
