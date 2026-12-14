#!/usr/bin/env python3
"""fb2png.py RAW OUT WIDTH HEIGHT STRIDE

The loader's `oem screenshot` stages the raw framebuffer (eight bits a colour,
BGRA, STRIDE bytes per row). Write it as an RGB PNG with the standard library
only: zlib, struct.
"""
import struct, sys, zlib


def chunk(tag, data):
    return (struct.pack('>I', len(data)) + tag + data +
            struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff))


def main():
    raw, out, width, height, stride = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
    data = open(raw, 'rb').read()
    if len(data) < stride * height:
        print(f'{raw}: {len(data)} bytes, need {stride * height}')
        return 2
    rows = []
    for y in range(height):
        line = data[y * stride:y * stride + width * 4]
        # BGRA -> RGB
        rgb = bytearray(width * 3)
        for x in range(width):
            b, g, r = line[4 * x], line[4 * x + 1], line[4 * x + 2]
            rgb[3 * x] = r
            rgb[3 * x + 1] = g
            rgb[3 * x + 2] = b
        rows.append(b'\x00' + bytes(rgb))
    body = zlib.compress(b''.join(rows), 9)
    ihdr = struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)
    png = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr) +
           chunk(b'IDAT', body) + chunk(b'IEND', b''))
    open(out, 'wb').write(png)
    print(f'{out}: {width}x{height}, {len(png)} bytes')
    return 0


sys.exit(main())
