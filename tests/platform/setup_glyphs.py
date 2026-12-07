"""Verify bitmap labels in platform window captures."""
from pathlib import Path


def setup_glyphs():
    root = Path(__file__).resolve().parents[2]
    font = {}
    for line in (root / "src/third_party/setup-glyphs.hex").read_text(encoding="ascii").splitlines():
        cp, data = line.split(":")
        stride = len(data) // 16
        font[chr(int(cp, 16))] = (stride * 4, [int(data[i:i+stride], 16) for i in range(0, len(data), stride)])
    return font


def check_glyphs(font, image, x, y, label):
    for char in label:
        width, rows = font[char]
        for j, row in enumerate(rows):
            for i in range(width):
                bright = min(image.getpixel((x+i, y+j))) > 96
                assert bright == bool(row & (1 << (width-1-i))), (label, char, i, j)
        x += width
