"""Draws src/app.ico: python tools/make_icon.py [preview.png]   (needs pillow)
A sheet like in the MarkPad++ icon, in teal, with the water of a fjord."""
import math
import os
import sys

from PIL import Image, ImageDraw, ImageFont

SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
FONT = os.path.join(os.environ["WINDIR"], "Fonts", "segoeuib.ttf")
NAVY, TOP, BOTTOM = ((20, 32, 48), (9, 16, 28)), (94, 234, 212), (13, 148, 136)


def gradient(size, top, bottom):
    column = Image.new("RGB", (1, size))
    for y in range(size):
        column.putpixel((0, y), tuple(round(a + (b - a) * y / (size - 1)) for a, b in zip(top, bottom)))
    return column.resize((size, size))


def draw(size, tile=True):
    """In units of 1/256 of the icon. Small sizes get thicker lines and only the letter.
    tile=False leaves out the dark ground."""
    k = 8 if size < 100 else 4
    s = size * k / 256
    small = size < 40
    px = lambda *v: [x * s for x in v]
    mask = lambda: Image.new("L", (size * k, size * k))
    icon = Image.new("RGBA", (size * k, size * k))

    if tile:
        ground = mask()
        ImageDraw.Draw(ground).rounded_rectangle(px(8, 8, 248, 248), 52 * s, fill=255)
        icon.paste(gradient(size * k, *NAVY), mask=ground)

    # The sheet with its folded corner.
    left, top, right, bottom, fold, pen = (44, 34, 212, 222, 56, 20) if small else (56, 42, 200, 214, 46, 9)
    teal = mask()
    d = ImageDraw.Draw(teal)
    outline = [(left, top), (right - fold, top), (right, top + fold), (right, bottom), (left, bottom)]
    d.line([(x * s, y * s) for x, y in outline + outline[:2]], fill=255, width=round(pen * s), joint="curve")
    for x, y in outline:
        d.ellipse(px(x - pen / 2, y - pen / 2, x + pen / 2, y + pen / 2), fill=255)
    d.polygon(px(right - fold, top, right, top + fold, right - fold, top + fold), fill=255)

    font = ImageFont.truetype(FONT, round((148 if small else 104) * s))
    white = mask()
    x, y = (128, 142) if small else (116, 113)
    ImageDraw.Draw(white).text((x * s, y * s), "P", 255, font, anchor="mm")
    if not small:
        r = 4 * s
        for middle in (176, 194):
            for i in range(465):  # a round pen, moved in small steps
                x = (left + 14 + i / 4) * s
                y = (middle - 5 * math.cos(i / 464 * 4 * math.pi)) * s
                d.ellipse((x - r, y - r, x + r, y + r), fill=255)
    icon.paste(gradient(size * k, TOP, BOTTOM), mask=teal)
    icon.paste((255, 255, 255), mask=white)
    return icon.resize((size, size), Image.LANCZOS)


if __name__ == "__main__":
    images = {n: draw(n) for n in SIZES}
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "app.ico")
    images[256].save(out, sizes=[(n, n) for n in SIZES], append_images=list(images.values()))
    if len(sys.argv) > 1:  # a sheet to look at
        sheet = Image.new("RGB", (900, 270), (120, 120, 120))
        x = 6
        for n in reversed(SIZES):
            sheet.paste(images[n], (x, 6), images[n])
            x += n + 10
        sheet.save(sys.argv[1])
