"""Build the multi-resolution Windows icon using only the Python standard library."""

from pathlib import Path
from struct import pack
import sys
import zlib


def sample(x, y):
    # The artwork is defined in a 64-unit square. The violet ribbon folds
    # across the cyan one, casting a narrow shadow along the inner crease.
    dx = max(abs(x - 32) - 17, 0)
    dy = max(abs(y - 32) - 17, 0)
    radius2 = dx * dx + dy * dy
    if radius2 > 14 * 14:
        return None
    if 14 <= y < 52:
        v = (y - 14) / 38
        right = x + 17.5 * v
        if 43 <= right < 56:
            return 202 - 113 * v, 158 - 49 * v, 255
        if 8 <= x - 17.5 * v < 21:
            shade = max(0, 1 - abs(right - 43) / 5)
            return 97 - 39 * v, 250 - 96 * v - 70 * shade, 255 - 36 * shade
    glow = 1 - (x + y) / 128
    rim = 38 if radius2 > 13.2 * 13.2 else 0
    return 16 + 35 * glow + rim, 13 + 41 * glow + rim, 47 + 76 * glow + rim


def chunk(kind, data):
    return pack(">I", len(data)) + kind + data + pack(">I", zlib.crc32(kind + data))


def png(size):
    # Average visible samples only, as PNG stores straight alpha.
    n = 8 if size <= 64 else 4
    step = 64 / size
    offsets = [(i + 0.5) * step / n for i in range(n)]
    rows = bytearray()
    for y in range(size):
        rows.append(0)  # No scanline filter.
        for x in range(size):
            r = g = b = count = 0
            for dy in offsets:
                for dx in offsets:
                    rgb = sample(x * step + dx, y * step + dy)
                    if rgb:
                        r += rgb[0]
                        g += rgb[1]
                        b += rgb[2]
                        count += 1
            scale = max(count, 1)
            rows.extend((round(r / scale), round(g / scale), round(b / scale),
                         round(255 * count / (n * n))))
    header = pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def build():
    sizes = (16, 32, 48, 64, 256)
    directory = bytearray(pack("<HHH", 0, 1, len(sizes)))
    images = bytearray()
    for size in sizes:
        data = png(size)
        side = size % 256  # ICO uses 0 to indicate 256.
        offset = 6 + 16 * len(sizes) + len(images)
        directory.extend(pack("<BBBBHHII", side, side, 0, 0, 1, 32, len(data), offset))
        images.extend(data)
    return directory + images


if __name__ == "__main__":
    Path(sys.argv[1]).write_bytes(build())
