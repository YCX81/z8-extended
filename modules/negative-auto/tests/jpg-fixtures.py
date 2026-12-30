# SPDX-License-Identifier: GPL-3.0-only
"""Synthetic IFD1 inputs for the offline host suite. No camera photos or Pillow."""
from pathlib import Path
import struct
import sys


def segment(marker, data):
    return struct.pack(">BBH", 255, marker, len(data) + 2) + data


def thumbnail(base, scene, sy):
    """Baseline JPEG of constant-color blocks, 4:2:2 or 4:2:0, DC + EOB only."""
    # Quantize DC by 8, so a block's coefficient is its sample minus 128.
    quant = b"".join(bytes([i]) + bytes([8]) * 64 for i in (0, 1))
    # Four-bit codes for DC categories 0..8 and a one-bit AC end-of-block.
    huff = b"".join(bytes([i, 0, 0, 0, 9]) + bytes(12) + bytes(range(9))
                    + bytes([16 + i, 1]) + bytes(16) for i in (0, 1))
    frame = bytes([8, 0, 120, 0, 160, 3, 1, 32 + sy, 0, 2, 17, 1, 3, 17, 1])
    scan = bytes([3, 1, 0, 2, 17, 3, 17, 0, 63, 0])
    pred = [128] * 3
    bits = []
    for y in range(0, 120, 8 * sy):
        for x in range(0, 160, 16):
            r, g, b = base
            if scene and 16 <= x < 144 and 16 <= y < 104:
                v = (x + 3 * y) % 78
                r, g, b = 89 + v, 48 + v // 2, 21 + v // 3
            samples = [round(.299*r + .587*g + .114*b),
                       round(128 - .168736*r - .331264*g + .5*b),
                       round(128 + .5*r - .418688*g - .081312*b)]
            for c in [0] * (2 * sy) + [1, 2]:
                diff = samples[c] - pred[c]
                pred[c] = samples[c]
                n = diff.bit_length()
                bits.append(f"{n:04b}")
                if n:
                    bits.append(f"{diff if diff > 0 else diff + (1 << n) - 1:0{n}b}")
                bits.append("0")
    stream = "".join(bits)
    stream += "1" * (-len(stream) % 8)
    raw = int(stream, 2).to_bytes(len(stream) // 8, "big")
    return (b"\xff\xd8" + segment(219, quant) + segment(192, frame)
            + segment(196, huff) + segment(218, scan)
            + raw.replace(b"\xff", b"\xff\0") + b"\xff\xd9")


def fixture(color, scene, sy):
    pic = thumbnail(color, scene, sy)
    order = "<" if sy == 1 else ">"
    tiff = (b"II" if sy == 1 else b"MM") + struct.pack(order + "HIHIH", 42, 8, 0, 14, 2)
    tiff += struct.pack(order + "HHIIHHIII", 513, 4, 1, 44, 514, 4, 1, len(pic), 0)
    exif = (b"Exif\0\0" + tiff + pic).ljust(65532, b"\0")
    return b"\xff\xd8" + segment(225, exif) + b"\xff\xd9"


if __name__ == "__main__":
    dest = Path(sys.argv[1])
    for tag, color, scene, sy in [
        ("base", (222, 151, 73), False, 1), ("mono", (182, 182, 182), False, 2),
        ("frame", (233, 155, 74), True, 1), ("other", (212, 162, 110), True, 2),
    ]:
        (dest / (tag + ".jpg")).write_bytes(fixture(color, scene, sy))
