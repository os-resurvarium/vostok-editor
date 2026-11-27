"""Draws src/editor/resources/vostok.ico: an amber V on a dark rounded square (colours of themes/rough_dark.ini)."""

# Usage: python scripts/make_icon.py   (needs Pillow; the .ico is committed, so a build does not)

import os

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ICON = os.path.join(ROOT, 'src', 'editor', 'resources', 'vostok.ico')
SIZES = [16, 32, 48, 256]
DRAWN = 1024  # drawn large, then scaled down for smooth edges
BACKGROUND = '#1b1813'  # bg.panel
EDGE = '#443b2e'  # line.edge
ACCENT = '#e0a033'  # accent
LETTER_V = [(210, 250), (400, 250), (512, 640), (624, 250), (814, 250), (592, 800), (432, 800)]


def draw_mark():
    """Returns the mark as an RGBA image of DRAWN pixels."""
    image = Image.new('RGBA', (DRAWN, DRAWN), (0, 0, 0, 0))
    canvas = ImageDraw.Draw(image)
    canvas.rounded_rectangle((16, 16, DRAWN - 16, DRAWN - 16), radius=210, fill=BACKGROUND, outline=EDGE, width=28)
    canvas.polygon(LETTER_V, fill=ACCENT)
    return image


if __name__ == '__main__':
    draw_mark().save(ICON, sizes=[(size, size) for size in SIZES])
    print(f'{ICON}: {os.path.getsize(ICON)} bytes')
