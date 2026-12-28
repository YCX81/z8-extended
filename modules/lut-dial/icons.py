# SPDX-License-Identifier: GPL-3.0-only
"""The two pictures of lut-dial, 72 x 36 pixels in 8-bit gray like the stock ones.

lut_dial_icon_lut is a cube and the letters LUT, drawn here. lut_dial_icon_both is that cube in front of
the stock picture of Picture Control. The stock part comes from the user's firmware when the module is
built, so this repository contains no stock artwork.
"""
import struct
import zlib

W, H = 72, 36
BASE = 0x40160000            # address of the first byte of MAIN
ICON_TABLE = 0x431D96D0      # stock pictures: u32 kind, u32 bytes, u64, u64 address
PICTURE_CONTROL = 0x1159

CUBE = [                     # outline and three open faces
    [(2, 10), (16, 2), (30, 10), (30, 26), (16, 34), (2, 26)],
    [(7, 11), (16, 6), (25, 11), (16, 16)],
    [(5.5, 14), (14.25, 19), (14.25, 29), (5.5, 24)],
    [(17.75, 19), (26.5, 14), (26.5, 24), (17.75, 29)],
]
LETTERS = [
    [(34, 8), (38, 8), (38, 24), (44, 24), (44, 28), (34, 28)],
    [(46, 8), (50, 8), (50, 23), (51, 24), (53, 24), (54, 23), (54, 8), (58, 8), (58, 24), (54, 28), (50, 28), (46, 24)],
    [(60, 8), (72, 8), (72, 12), (68, 12), (68, 28), (64, 28), (64, 12), (60, 12)],
]


def draw(shapes):
    """Even-odd fill with 8 x 8 samples per pixel."""
    n = 8
    pixels = [[0] * W for _ in range(H)]
    for row in range(H * n):
        y = (row + .5) / n
        xs = sorted(x0 + (x1 - x0) * (y - y0) / (y1 - y0) for p in shapes
                    for (x0, y0), (x1, y1) in zip(p, p[1:] + p[:1]) if (y0 > y) != (y1 > y))
        for left, right in zip(xs[::2], xs[1::2]):
            for x in range(round(left * n), round(right * n)):
                pixels[row // n][x // n] += 1
    return [[round(255 * v / n ** 2) for v in row] for row in pixels]


def encode(pixels):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    raw = b''.join(bytes([0, *row]) for row in pixels)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 0, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def decode(png):
    """Pixels of an 8-bit gray PNG of this size."""
    if png[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('The stock picture is not a PNG file')
    at, data, head = 8, b'', b''
    while at < len(png):
        size, kind = struct.unpack_from('>I4s', png, at)
        body = png[at + 8:at + 8 + size]
        at += size + 12
        if kind == b'IHDR':
            head = body
        elif kind == b'IDAT':
            data += body
    if head != struct.pack('>IIBBBBB', W, H, 8, 0, 0, 0, 0):
        raise ValueError('The stock picture has another size or format')
    raw, rows, above = zlib.decompress(data), [], [0] * W
    for y in range(H):
        kind, *line = raw[y * (W + 1):(y + 1) * (W + 1)]
        for x in range(W):
            a, b, c = line[x - 1] if x else 0, above[x], above[x - 1] if x else 0
            p = a + b - c
            paeth = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            line[x] = (line[x] + (0, a, b, (a + b) // 2, paeth)[kind]) & 255
        rows.append(line)
        above = line
    return rows


def shrink(to, x, y, w, h, source, u, v, sw, sh):
    """Copy the area (u, v, sw, sh) to (x, y, w, h). Each pixel is the mean of what it covers."""
    def parts(size, full):
        return [[(k, min((i + 1) * full, (k + 1) * size) - max(i * full, k * size))
                 for k in range(i * full // size, -(-(i + 1) * full // size))] for i in range(size)]
    columns, lines = parts(w, sw), parts(h, sh)
    for j in range(h):
        for i in range(w):
            total = sum(source[v + b][u + a] * p * q for b, q in lines[j] for a, p in columns[i])
            to[y + j][x + i] = (total + sw * sh // 2) // (sw * sh)


def combine(picture_control, lut):
    out = [[0] * W for _ in range(H)]
    # Picture Control goes to the lower right. Its frame is set to two full pixels with a gap inside,
    # except where the small square sticks out.
    shrink(out, 33, 11, 30, 23, picture_control, 18, 3, 37, 30)
    for y in range(11, 34):
        for x in range(33, 62):
            if x == 61:
                if not 24 <= y < 29:
                    out[y][x] = 0
            elif y <= 12 or y >= 32 or x <= 34 or (x >= 59 and not 24 <= y < 29):
                out[y][x] = 255
            elif y in (13, 31) or x == 35 or (x == 58 and not 23 <= y < 30):
                out[y][x] = 0
    # The cube goes to the upper left, in front, with an empty line around it.
    cube = [[0] * W for _ in range(H)]
    shrink(cube, 10, 1, 27, 29, lut, 2, 2, 28, 32)
    for y in range(1, 30):
        solid = [x for x in range(W) if cube[y][x] >= 64]
        for x in range(solid[0], solid[-1] + 1) if solid else ():
            for dy in range(-2, 3):
                for dx in range(-2, 3):
                    if dx * dx + dy * dy <= 5 and y + dy >= 0:
                        out[y + dy][x + dx] = 0
    return [[c or o for c, o in zip(*rows)] for rows in zip(cube, out)]


def stock_icon(stock, number):
    kind, size, _, address = struct.unpack_from('<IIQQ', stock, ICON_TABLE - BASE + 24 * number)
    if kind != 256 or not 0 < size < 4096 or not BASE <= address < BASE + len(stock) - size:
        raise ValueError(f'The stock firmware has no picture {number:#x} at the expected place')
    return bytes(stock[address - BASE:address - BASE + size])


def icon(name, stock):
    lut = draw(CUBE + LETTERS)
    if name == 'lut_dial_icon_lut':
        return encode(lut)
    if name == 'lut_dial_icon_both':
        return encode(combine(decode(stock_icon(stock, PICTURE_CONTROL)), lut))
    raise ValueError(f'Unknown picture {name}')
