#!/usr/bin/env python3
"""Connect to ESP32-S31-Audio over BLE GATT and stream 8 kHz mono PCM audio."""

import argparse
import asyncio
import math
import struct
import sys
import wave

from bleak import BleakClient, BleakScanner

TARGET_NAME = "ESP32-S31-Audio"
CHAR_AUDIO_RX = "12345678-1234-5678-1234-56789abcdef1"
CHAR_AUDIO_STAT = "12345678-1234-5678-1234-56789abcdef2"
SAMPLE_RATE_HZ = 8000
CHUNK_SAMPLES = 120  # 120 samples = 240 bytes = 15 ms @ 8 kHz


def build_melody_pcm(duration_s: float = 3.0) -> bytes:
    """Generate a clear multi-note harmonic chime at 8 kHz 16-bit mono PCM."""
    notes = [523.25, 659.25, 783.99, 1046.50, 783.99, 1046.50]
    total_samples = int(SAMPLE_RATE_HZ * duration_s)
    note_len = max(1, total_samples // len(notes))
    pcm = bytearray()

    for i in range(total_samples):
        idx = min(len(notes) - 1, i // note_len)
        pos_in_note = i % note_len
        env = min(1.0, pos_in_note / 160.0) * min(1.0, (note_len - pos_in_note) / 240.0)
        t = i / SAMPLE_RATE_HZ
        val = int(16000.0 * env * math.sin(2.0 * math.pi * notes[idx] * t))
        val = max(-32768, min(32767, val))
        pcm += struct.pack("<h", val)
    return bytes(pcm)


def load_wav_8k_mono(path: str) -> bytes:
    """Load a PCM WAV file and resample/downmix roughly to 8 kHz 16-bit mono."""
    with wave.open(path, "rb") as wf:
        ch = wf.getnchannels()
        sw = wf.getsampwidth()
        sr = wf.getframerate()
        raw = wf.readframes(wf.getnframes())

    if sw != 2:
        raise ValueError(f"Only 16-bit PCM WAV supported (got {sw * 8}-bit)")
    total_frames = len(raw) // (2 * ch)
    mono = []
    for i in range(total_frames):
        s = 0
        for c in range(ch):
            s += struct.unpack_from("<h", raw, (i * ch + c) * 2)[0]
        mono.append(int(s / ch))

    out_len = max(1, int(len(mono) * SAMPLE_RATE_HZ / sr))
    pcm = bytearray()
    for i in range(out_len):
        src_pos = i * sr / SAMPLE_RATE_HZ
        idx = min(len(mono) - 1, int(src_pos))
        pcm += struct.pack("<h", mono[idx])
    return bytes(pcm)


async def main() -> int:
    parser = argparse.ArgumentParser(description="Stream audio over BLE to ESP32-S31")
    parser.add_argument("--name", default=TARGET_NAME, help="BLE device name to connect")
    parser.add_argument("--wav", default=None, help="Optional WAV file path")
    parser.add_argument("--duration", type=float, default=3.0, help="Synthesized melody seconds")
    args = parser.parse_args()

    print(f"Scanning for BLE device '{args.name}'...")
    dev = await BleakScanner.find_device_by_name(args.name, timeout=12.0)
    if dev is None:
        print(f"ERROR: BLE device '{args.name}' not found", file=sys.stderr)
        return 2

    print(f"Found {dev.name} [{dev.address}], connecting...")
    pcm = load_wav_8k_mono(args.wav) if args.wav else build_melody_pcm(args.duration)
    chunk_bytes = CHUNK_SAMPLES * 2
    chunk_sec = CHUNK_SAMPLES / SAMPLE_RATE_HZ

    async with BleakClient(dev, timeout=15.0) as client:
        # The MTU exchange finishes shortly after connecting (Windows reports 23 until then).
        for _ in range(30):
            if client.mtu_size - 3 >= chunk_bytes:
                break
            await asyncio.sleep(0.1)
        if client.mtu_size - 3 < chunk_bytes:
            print(f"ERROR: MTU {client.mtu_size} too small for {chunk_bytes}-byte chunks", file=sys.stderr)
            return 3
        print(f"Connected={client.is_connected}, MTU={client.mtu_size}")
        total_chunks = (len(pcm) + chunk_bytes - 1) // chunk_bytes
        print(f"Streaming {len(pcm)} bytes ({len(pcm) / (2 * SAMPLE_RATE_HZ):.2f}s @ 8kHz mono) in {total_chunks} chunks...")
        t0 = asyncio.get_running_loop().time()
        for idx, off in enumerate(range(0, len(pcm), chunk_bytes), start=1):
            pkt = pcm[off : off + chunk_bytes]
            await client.write_gatt_char(CHAR_AUDIO_RX, pkt, response=False)
            target_t = t0 + idx * chunk_sec
            delay = target_t - asyncio.get_running_loop().time()
            if delay > 0:
                await asyncio.sleep(delay)

        await asyncio.sleep(0.25)
        stat_raw = await client.read_gatt_char(CHAR_AUDIO_STAT)
        if len(stat_raw) >= 12:
            rate_hz, rx_pkts, rx_bytes = struct.unpack("<III", stat_raw[:12])
            print(f"Board BLE Audio Status: rate={rate_hz} Hz rx_pkts={rx_pkts} rx_bytes={rx_bytes}")
        else:
            print(f"Board status raw: {stat_raw.hex()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(asyncio.run(main()))
