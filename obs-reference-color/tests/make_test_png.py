#!/usr/bin/env python3
"""Writes simple RGB PNG test images.

  make_test_png.py solid OUT W H R G B        solid color
  make_test_png.py hgrad OUT W H              horizontal gray ramp, black -> white
  make_test_png.py split OUT W H FRAC R G B   left FRAC of width in (R,G,B), rest white
  make_test_png.py ramp OUT W H LO HI         horizontal gray ramp from LO to HI (0..255)
"""
import struct
import sys
import zlib


def chunk(tag: bytes, data: bytes) -> bytes:
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)


def write_png(path, w, h, pixel_at):
    rows = bytearray()
    for y in range(h):
        rows.append(0)  # filter: none
        for x in range(w):
            rows += bytes(pixel_at(x, y, w))
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(rows), 6))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def main() -> None:
    mode, out = sys.argv[1], sys.argv[2]
    w, h = int(sys.argv[3]), int(sys.argv[4])
    if mode == "solid":
        c = tuple(int(v) for v in sys.argv[5:8])
        write_png(out, w, h, lambda x, y, W: c)
    elif mode == "hgrad":
        write_png(out, w, h, lambda x, y, W: (round(255 * x / (W - 1)),) * 3)
    elif mode == "split":
        frac = float(sys.argv[5])
        c = tuple(int(v) for v in sys.argv[6:9])
        write_png(out, w, h, lambda x, y, W: c if x < frac * W else (255, 255, 255))
    elif mode == "ramp":
        lo, hi = int(sys.argv[5]), int(sys.argv[6])
        write_png(out, w, h, lambda x, y, W: (round(lo + (hi - lo) * x / (W - 1)),) * 3)
    else:
        raise SystemExit(f"unknown mode: {mode}")


if __name__ == "__main__":
    main()
