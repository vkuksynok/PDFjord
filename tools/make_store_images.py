"""Draws the pictures for the Microsoft Store into store/: python tools/make_store_images.py   (needs pillow)
store/package/Assets goes into the MSIX package, store/logos is uploaded in Partner Center."""
import os

from PIL import Image, ImageDraw, ImageFont

from make_icon import FONT, NAVY, draw, gradient

STORE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "store")
SCALES = (100, 125, 150, 200, 400)
TARGETS = (16, 20, 24, 30, 32, 36, 40, 48, 60, 64, 72, 80, 96, 256)


def save(image, *path):
    file = os.path.join(STORE, *path)
    os.makedirs(os.path.dirname(file), exist_ok=True)
    image.save(file, optimize=True)


def poster(width, height, sheet, middle, name=0):
    """The sheet on a dark ground that fills the whole picture, with the name below it if there is room."""
    image = gradient(max(width, height), *NAVY).resize((width, height))
    glyph = draw(sheet, tile=False)
    image.paste(glyph, ((width - sheet) // 2, middle - sheet // 2), glyph)
    if name:
        ImageDraw.Draw(image).text((width // 2, middle + sheet * 0.45), "PDFjord", "white",
                                   ImageFont.truetype(FONT, name), anchor="mt")
    return image


for scale in SCALES:
    px = lambda n: int(n * scale / 100 + 0.5)
    for name, size in ("Square44x44Logo", 44), ("StoreLogo", 50):
        save(draw(px(size)), "package", "Assets", "%s.scale-%d.png" % (name, scale))
    for name, w, h in (("Square71x71Logo", 71, 71), ("Square150x150Logo", 150, 150),
                       ("Wide310x150Logo", 310, 150), ("Square310x310Logo", 310, 310)):
        save(poster(px(w), px(h), round(px(h) * 0.85), px(h) // 2), "package", "Assets", "%s.scale-%d.png" % (name, scale))
for size in TARGETS:
    for form in "", "_altform-unplated", "_altform-lightunplated":
        save(draw(size), "package", "Assets", "Square44x44Logo.targetsize-%d%s.png" % (size, form))

save(draw(300), "logos", "app-tile-300x300.png")
save(poster(2160, 2160, 1160, 660, 240), "logos", "box-art-2160x2160.png")
save(poster(1440, 2160, 1060, 680, 220), "logos", "poster-1440x2160.png")
