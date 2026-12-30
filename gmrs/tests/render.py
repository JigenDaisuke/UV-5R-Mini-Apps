#!/usr/bin/env python3
r"""Render the actual GMRS app with a stand-in LCD and validate drawing bounds.

  python3 gmrs/tests/render.py /path/to/firmware /tmp/gmrs-preview
"""
import os
import struct
import subprocess
import sys
import zlib

if len(sys.argv) != 3:
    sys.exit("Usage: python3 gmrs/tests/render.py /path/to/firmware /path/to/output")
ROOT = os.path.abspath(sys.argv[1])
SRC = os.path.join(ROOT, 'src')
OUT = os.path.abspath(sys.argv[2])
HERE = os.path.dirname(os.path.abspath(__file__))
SCALE = 4


def ppm_to_png(ppm, png):
    data = open(ppm, 'rb').read()
    parts = data.split(b'\n', 3)
    w, h = map(int, parts[1].split())
    px = parts[3]
    rows = []
    for y in range(h):
        row = px[y * w * 3:(y + 1) * w * 3]
        big = b''.join(row[x * 3:x * 3 + 3] * SCALE for x in range(w))
        rows.extend([b'\x00' + big] * SCALE)

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xFFFFFFFF)
    with open(png, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w * SCALE, h * SCALE, 8, 2, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(b''.join(rows), 9)) + chunk(b'IEND', b''))


def main():
    os.makedirs(OUT, exist_ok=True)
    exe = os.path.join(OUT, 'ui_preview.exe')
    sources = [os.path.join(SRC, 'ui', name + '.c') for name in
               ('screen_main', 'screen_apps', 'status', 'helper', 'font', 'userfont', 'icons')]
    flags = ['-Wl,-dead_strip'] if sys.platform == 'darwin' else ['-Wl,--gc-sections']
    subprocess.run(['gcc', '-std=c11', '-O1', '-ffunction-sections', '-fdata-sections', '-Wall', '-Wextra', '-Werror',
                    '-Wno-attributes', '-I', os.path.join(ROOT, 'tests', 'stubs'), '-I', SRC,
                    os.path.join(HERE, 'preview.c'), *sources,
                    os.path.join(SRC, 'radio', 'tones.c'), *flags, '-o', exe], check=True)
    r = subprocess.run([exe, OUT])
    for fn in sorted(os.listdir(OUT)):
        if fn.endswith('.ppm'):
            ppm_to_png(os.path.join(OUT, fn), os.path.join(OUT, fn[:-4] + '.png'))
            os.remove(os.path.join(OUT, fn))
    print('previews in %s' % os.path.relpath(OUT, ROOT))
    return r.returncode


if __name__ == '__main__':
    sys.exit(main())
