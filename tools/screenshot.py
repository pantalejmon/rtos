#!/usr/bin/env python3
"""
screenshot.py — zrzut ekranu płytki przez debugger (docs/08).

OpenOCD czyta bufor ramki RGB565 z SDRAM (0xC000_0000) i zapisuje go jako PNG.
Na czas odczytu (~2,5 s) zatrzymuje procesor — inaczej etykiety zmieniające
się w trakcie wyszłyby „ukośne” (górne wiersze z innej chwili niż dolne).
Tylko biblioteka standardowa.

    python3 tools/screenshot.py ekran.png
"""
import os
import struct
import subprocess
import sys
import tempfile
import zlib

W, H, FB = 480, 272, 0xC0000000
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def png(path, rgb):
    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + rgb[y * W * 3:(y + 1) * W * 3] for y in range(H))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 6)))
        f.write(chunk(b"IEND", b""))


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "ekran.png"
    with tempfile.TemporaryDirectory() as tmp:
        dump = os.path.join(tmp, "fb.bin")
        subprocess.run(["openocd", "-f", os.path.join(ROOT, "bsp/stm32f746g-disco/openocd.cfg"),
                        "-c", "init", "-c", "halt",
                        "-c", "dump_image %s 0x%08X %d" % (dump, FB, W * H * 2),
                        "-c", "resume", "-c", "exit"], check=True, capture_output=True)
        data = open(dump, "rb").read()
    rgb = bytearray()
    for (p,) in struct.iter_unpack("<H", data):
        r, g, b = (p >> 11) & 0x1F, (p >> 5) & 0x3F, p & 0x1F
        rgb += bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))
    png(out, bytes(rgb))
    print("zapisano", out)


if __name__ == "__main__":
    main()
