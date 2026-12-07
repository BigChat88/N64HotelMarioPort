"""
log_shots.py - turn the pictures a test ROM wrote to its log (make N64_SHOTS='20,40', see port/n64/display_n64.c)
into PNG files: build/n64/ares_out.log -> build/n64/shot_<seconds>.png

Usage: python tools/n64/log_shots.py [log] [out folder]
"""
import os
import struct
import sys
import zlib


def png(path, w, h, rows):
    raw = b"".join(b"\0" + bytes(r) for r in rows)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 6)))
        f.write(chunk(b"IEND", b""))


B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
VAL = {ch: i for i, ch in enumerate(B64)}


def num(text):
    v = 0
    for ch in text:
        v = v << 6 | VAL[ch]
    return v


def rgb(c):
    """15-bit colour (RGBA5551 without the alpha bit) -> 8-bit RGB"""
    r, g, b = (c >> 10) & 31, (c >> 5) & 31, c & 31
    return (r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2)


def main():
    log = sys.argv[1] if len(sys.argv) > 1 else "build/n64/ares_out.log"
    out = sys.argv[2] if len(sys.argv) > 2 else "build/n64"
    shot = None
    done = []

    def finish():
        if shot:
            name = os.path.join(out, "shot_%03d.png" % shot["sec"])
            png(name, shot["w"], shot["h"], shot["rows"])
            done.append(name)

    with open(log, "r", errors="replace") as f:
        for line in f:
            line = line.rstrip()
            if line.startswith("[shot] "):
                finish()
                sec, w, h, digits = (int(v) for v in line.split()[1:5])
                shot = {"sec": sec, "w": w, "h": h, "digits": digits, "pal": [],
                        "rows": [[0] * (w * 3) for _ in range(h)]}
            elif line.startswith("[pal]") and shot:
                shot["pal"].extend(rgb(num(t)) for t in line.split()[1:])
            elif line.startswith("[row] ") and shot:
                parts = line.split(" ")
                y, text, i, row, d = int(parts[1]), parts[2] if len(parts) > 2 else "", 0, [], shot["digits"]
                try:
                    while i < len(text):
                        k = 1
                        if text[i] == "!":
                            k = VAL[text[i + 1]] + 1
                            i += 2
                        v = num(text[i:i + d])
                        i += d
                        row.extend((shot["pal"][v] if d == 2 else rgb(v)) * k)
                except (KeyError, IndexError):
                    continue
                if 0 <= y < shot["h"] and len(row) == shot["w"] * 3:
                    shot["rows"][y] = row
    finish()
    for name in done:
        print(name)


if __name__ == "__main__":
    main()
