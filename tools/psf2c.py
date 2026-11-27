#!/usr/bin/env python3
"""
psf2c.py — zamienia font konsoli Linuksa (PSF1/PSF2, może być .gz) na tablicę C.

Bierze tylko drukowalne ASCII (0x20..0x7E), szuka glifów przez tablicę Unicode
fontu (kolejność glifów w PSF nie musi odpowiadać kodom ASCII). Każdy wiersz
glifu to jeden bajt, najstarszy bit = lewy piksel — działa dla szerokości ≤ 8.

Użycie:
  tools/psf2c.py /usr/share/consolefonts/Lat2-Terminus12x6.psf.gz font6x12 > third_party/font6x12/font6x12.c
"""
import gzip
import struct
import sys

FIRST, LAST = 0x20, 0x7E


def load(path):
    data = open(path, "rb").read()
    if data[:2] == b"\x1f\x8b":
        data = gzip.decompress(data)
    return data


def parse_psf(data):
    """Zwraca (szerokość, wysokość, lista glifów jako bajty, mapa kod->indeks glifu)."""
    if data[:2] == b"\x36\x04":                       # PSF1
        mode, height = data[2], data[3]
        count = 512 if mode & 1 else 256
        width, bpr, size, off = 8, 1, height, 4
        glyphs = [data[off + i * size: off + (i + 1) * size] for i in range(count)]
        table = data[off + count * size:] if mode & 2 else b""
        cmap = {}
        if table:
            pos = 0
            for idx in range(count):
                while pos + 1 < len(table):
                    (u,) = struct.unpack_from("<H", table, pos)
                    pos += 2
                    if u == 0xFFFF:
                        break
                    if u != 0xFFFE:
                        cmap.setdefault(u, idx)
        return width, height, glyphs, cmap

    if data[:4] == b"\x72\xb5\x4a\x86":               # PSF2
        _, hdr, flags, count, size, height, width = struct.unpack_from("<7I", data, 4)
        glyphs = [data[hdr + i * size: hdr + (i + 1) * size] for i in range(count)]
        cmap = {}
        if flags & 1:
            table = data[hdr + count * size:]
            pos = 0
            for idx in range(count):
                entry = bytearray()
                while pos < len(table) and table[pos] != 0xFF:
                    entry.append(table[pos])
                    pos += 1
                pos += 1
                # pojedyncze znaki (pomijamy sekwencje po 0xFE)
                for ch in bytes(entry).split(b"\xfe")[0].decode("utf-8", "replace"):
                    cmap.setdefault(ord(ch), idx)
        return width, height, glyphs, cmap

    sys.exit("to nie jest plik PSF")


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    path, name = sys.argv[1], sys.argv[2]
    width, height, glyphs, cmap = parse_psf(load(path))
    if width > 8:
        sys.exit(f"szerokość {width} > 8 nieobsługiwana")

    out = []
    out.append(f"/* Wygenerowane przez tools/psf2c.py z {path.rsplit('/', 1)[-1]} — nie edytuj ręcznie. */")
    out.append(f'#include "{name}.h"')
    out.append("")
    out.append(f"const uint8_t {name}_glyphs[{LAST - FIRST + 1}][{height}] = {{")
    for code in range(FIRST, LAST + 1):
        idx = cmap.get(code, code)
        g = glyphs[idx]
        rows = ", ".join(f"0x{g[r]:02x}" for r in range(height))
        shown = chr(code) if code not in (0x5C,) else "backslash"
        out.append(f"    {{ {rows} }},  /* 0x{code:02x} '{shown}' */")
    out.append("};")
    print("\n".join(out))
    print(f"/* {width}x{height} */", file=sys.stderr)


if __name__ == "__main__":
    main()
