#!/usr/bin/env python3
"""Generate the image set the imgsoak probe cycles through.

The probe exists to find out whether Qt releases a decoded image when the <Image> that
asked for it unmounts, and that question is only interesting if the set OVERRUNS the
cache: QQuickPixmapCache is 48 MB by default and 64 images at 512x512 decode to 64 MB of
ARGB32, so eviction has to run. What must NOT overrun is the television's /media/developer
partition, which has been seen at 97% full - so every image is a smooth gradient, which
zlib compresses to a few kilobytes while still decoding to the full megabyte. That ratio
(about 1 MB in memory for ~5 KB on disk) is the whole reason these are generated rather
than photographed.

Deterministic: index n always produces the same bytes, so a rerun is comparable with the
run before it, and the set can be regenerated on the TV instead of copied.

Stdlib only. Pillow happens to be installed on this machine, but a probe fixture that
cannot be regenerated wherever the repository is checked out is a fixture that goes stale,
and PNG's own filters do all the work here anyway: every row is the row above shifted by
one pixel, so a Sub filter turns each into a run of near-constant deltas.

  python3 scripts/gen-soak-images.py [outdir] [-n 64] [-s 512]
"""

import argparse
import colorsys
import os
import struct
import sys
import zlib


def png_chunk(tag, data):
    body = tag + data
    return struct.pack('>I', len(data)) + body + struct.pack('>I', zlib.crc32(body))


def write_png(path, width, height, scanlines):
    """scanlines: an iterable of already-filtered rows, each led by its filter byte."""
    header = struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)  # 8-bit truecolour RGB
    raw = b''.join(scanlines)
    with open(path, 'wb') as out:
        out.write(b'\x89PNG\r\n\x1a\n')
        out.write(png_chunk(b'IHDR', header))
        out.write(png_chunk(b'IDAT', zlib.compress(raw, 9)))
        out.write(png_chunk(b'IEND', b''))
    return os.path.getsize(path)


def ramp(index, count, size):
    """The colour of diagonal band s, for s in 0 .. 2*(size-1), as a flat RGB buffer.

    Hue turns with the index so neighbouring images in the window are told apart at a
    glance, and turns again along the diagonal so a single image is visibly a gradient
    rather than a flat fill.
    """
    span = 2 * size - 1
    base = (index / float(count)) % 1.0
    buf = bytearray(3 * span)
    for s in range(span):
        t = s / float(span - 1)
        hue = (base + 0.18 * t) % 1.0
        sat = 0.45 + 0.40 * t
        val = 0.30 + 0.62 * (1.0 - t)
        r, g, b = colorsys.hsv_to_rgb(hue, sat, val)
        buf[3 * s] = int(r * 255.0 + 0.5)
        buf[3 * s + 1] = int(g * 255.0 + 0.5)
        buf[3 * s + 2] = int(b * 255.0 + 0.5)
    return bytes(buf)


def sub_filter(row):
    """PNG filter type 1 applied to one raw RGB row."""
    out = bytearray(len(row))
    out[0:3] = row[0:3]
    for i in range(3, len(row)):
        out[i] = (row[i] - row[i - 3]) & 0xFF
    return bytes(out)


MARKER_ROWS = 32  # eight 32x32 cells across the top spell the index in binary


def generate(index, count, size, path):
    pal = ramp(index, count, size)
    # Sub-filtered form of the palette: byte s+3 minus byte s, once, reused by every row
    # that is a plain shift of it. Without this the filtering alone is 25 million Python
    # loop iterations for the set.
    deltas = bytes((pal[i + 3] - pal[i]) & 0xFF for i in range(len(pal) - 3))

    # Even indices read down-right, odd ones down-left, so the set does not look like one
    # image recoloured 64 times.
    def offset(y):
        return y if index % 2 == 0 else (size - 1 - y)

    rows = []
    for y in range(size):
        start = offset(y)
        if y < MARKER_ROWS:
            raw = bytearray(pal[3 * start:3 * (start + size)])
            for bit in range(8):
                on = (index >> (7 - bit)) & 1
                x0 = bit * (size // 8)
                for x in range(x0 + 2, x0 + (size // 8) - 2):
                    raw[3 * x] = 245 if on else 20
                    raw[3 * x + 1] = 245 if on else 20
                    raw[3 * x + 2] = 245 if on else 20
            rows.append(b'\x01' + sub_filter(bytes(raw)))
        else:
            rows.append(b'\x01' + pal[3 * start:3 * start + 3] +
                        deltas[3 * start:3 * (start + size - 1)])
    return write_png(path, size, size, rows)


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('outdir', nargs='?', default='soak-images',
                    help='directory to write NNN.png into (created if absent)')
    ap.add_argument('-n', '--count', type=int, default=64, help='how many images (default 64)')
    ap.add_argument('-s', '--size', type=int, default=512,
                    help='edge length in pixels (default 512)')
    args = ap.parse_args(argv)

    if args.size % 8:
        ap.error('--size must be a multiple of 8 (the index marker is eight cells wide)')

    os.makedirs(args.outdir, exist_ok=True)
    total = 0
    largest = 0
    for i in range(args.count):
        path = os.path.join(args.outdir, '%03d.png' % i)
        written = generate(i, args.count, args.size, path)
        total += written
        largest = max(largest, written)

    decoded = args.count * args.size * args.size * 4
    print('wrote %d images of %dx%d into %s' % (args.count, args.size, args.size, args.outdir))
    print('disk total %d bytes (%.1f KB), largest %d bytes, mean %d bytes'
          % (total, total / 1024.0, largest, total // args.count))
    print('decoded as ARGB32 %d bytes (%.1f MB), ratio %.0f:1'
          % (decoded, decoded / 1048576.0, decoded / float(total)))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
