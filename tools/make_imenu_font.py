#!/usr/bin/env python3
"""Make src/platform/z50ii_c103/z50ii_imenu_font.h: printable ASCII with 16 grey levels.

The font is Aileron Regular by Sora Sagano, CC0 1.0 (public domain), as it comes with Pillow 10.1 and later.
"""
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

SIZE, HEIGHT = 29, 32
OUT = Path(__file__).resolve().parents[1] / 'src/platform/z50ii_c103/z50ii_imenu_font.h'


def main():
    font = ImageFont.load_default(SIZE)
    if font.getname() != ('Aileron', 'Regular'):
        raise SystemExit(f'unexpected font {font.getname()}')
    ascent, _ = font.getmetrics()
    data, at, wide = [], [], []
    for code in range(0x20, 0x7f):
        ch = chr(code)
        left, _, right, _ = font.getbbox(ch, anchor='ls')
        advance = max(1, round(font.getlength(ch)))
        lead = max(0, -left)
        width = max(advance, right) + lead
        width += width & 1
        cell = Image.new('L', (width, HEIGHT))
        ImageDraw.Draw(cell).text((lead, 25), ch, fill=255, font=font, anchor='ls')
        px = [(v * 15 + 127) // 255 for v in cell.tobytes()]
        at.append(len(data))
        wide.append((width, min(255, advance + lead)))
        data += [px[i] << 4 | px[i + 1] for i in range(0, len(px), 2)]
    assert ascent and len(data) < 65536
    text = ['/* Made by tools/make_imenu_font.py. Do not edit. Aileron Regular by Sora Sagano, CC0 1.0 (public domain). */',
            '#include <stdint.h>', f'enum {{ FONT_H = {HEIGHT}u, FONT_FIRST = 0x20u, FONT_LAST = 0x7eu }};',
            '/* where the glyph is, its width in pixels (even) and how far the next one is */',
            'static const struct { uint16_t at; uint8_t width, advance; } font_glyph[] = {']
    rows = [f'{{{a}u, {w}u, {n}u}}' for a, (w, n) in zip(at, wide)]
    text += ['    ' + ', '.join(rows[i:i + 6]) + ',' for i in range(0, len(rows), 6)]
    text += ['};', '/* two pixels in a byte, the left one in the high half */', 'static const uint8_t font_bits[] = {']
    text += ['    ' + ','.join(str(v) for v in data[i:i + 32]) + ',' for i in range(0, len(data), 32)]
    text += ['};', '']
    OUT.write_text('\n'.join(text), encoding='utf-8')
    print(OUT.name, len(data), 'bytes')


if __name__ == '__main__':
    sys.exit(main())
