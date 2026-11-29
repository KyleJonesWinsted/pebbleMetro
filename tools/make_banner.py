#!/usr/bin/env python3
"""Build the 720x320 app store banner (store/banner.png) from the store screenshots.

Run with pebble-tool's Python (it has Pillow), after tools/store_screenshots.py:
    ~/.local/share/uv/tools/pebble-tool/bin/python tools/make_banner.py
"""
import os

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SHOTS = os.path.join(ROOT, "store", "screenshots")
OUT = os.path.join(ROOT, "store", "banner.png")
FONTS = "/usr/share/fonts/google-noto"
W, H = 720, 320
S = 2  # draw at 2x, downsample for smooth edges

NAVY = (0, 26, 64)
NAVY_LIGHT = (10, 52, 110)
LINES = [(0, 83, 160), (0, 129, 69), (247, 148, 29), (237, 28, 36)]  # blue, green, orange, red lines


def font(name, size):
    return ImageFont.truetype(os.path.join(FONTS, "NotoSans-{}.ttf".format(name)), size * S)


def shot(name, scale):
    im = Image.open(os.path.join(SHOTS, name)).convert("RGBA")
    im = im.resize((int(im.width * scale * S), int(im.height * scale * S)), Image.LANCZOS)
    if name.startswith(("gabbro", "chalk")):  # round screens: clip to the circle
        mask = Image.new("L", im.size, 0)
        ImageDraw.Draw(mask).ellipse((0, 0, im.width - 1, im.height - 1), fill=255)
        im.putalpha(mask)
    return im


def watch(canvas, im, x, y, round_face=False, bezel=8):
    """Paste a screenshot inside a simple dark watch body with a soft shadow."""
    b = bezel * S
    box = (x - b, y - b, x + im.width + b, y + im.height + b)
    shadow = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    sd = ImageDraw.Draw(shadow)
    off = 6 * S
    sbox = (box[0] + off, box[1] + off, box[2] + off, box[3] + off)
    if round_face:
        sd.ellipse(sbox, fill=(0, 0, 0, 140))
    else:
        sd.rounded_rectangle(sbox, radius=18 * S, fill=(0, 0, 0, 140))
    canvas.alpha_composite(shadow.filter(ImageFilter.GaussianBlur(10 * S)))
    d = ImageDraw.Draw(canvas)
    if round_face:
        d.ellipse(box, fill=(28, 30, 36), outline=(70, 74, 84), width=2 * S)
    else:
        d.rounded_rectangle(box, radius=18 * S, fill=(28, 30, 36), outline=(70, 74, 84), width=2 * S)
    canvas.alpha_composite(im, (x, y))


def main():
    c = Image.new("RGBA", (W * S, H * S), NAVY + (255,))
    d = ImageDraw.Draw(c)

    # Soft diagonal glow.
    glow = Image.new("RGBA", c.size, (0, 0, 0, 0))
    ImageDraw.Draw(glow).ellipse((300 * S, -200 * S, 900 * S, 400 * S), fill=NAVY_LIGHT + (255,))
    c.alpha_composite(glow.filter(ImageFilter.GaussianBlur(90 * S)))

    # Transit-map lines sweeping across the bottom.
    for i, col in enumerate(LINES):
        y = (236 + i * 14) * S
        pts = [(-20 * S, y), (250 * S, y), (330 * S, y - 80 * S), (760 * S, y - 80 * S)]
        d.line(pts, fill=col + (255,), width=7 * S, joint="curve")
    for x, i in [(110, 0), (200, 2)]:  # stations
        y = (236 + i * 14) * S
        r = 7 * S
        d.ellipse((x * S - r, y - r, x * S + r, y + r), fill="white", outline=NAVY, width=2 * S)

    # Text block.
    x0 = 36 * S
    d.text((x0, 52 * S), "MN Metro Bus", font=font("ExtraBold", 42), fill="white")
    d.text((x0, 110 * S), "Live Twin Cities departures", font=font("SemiBold", 19), fill=(214, 226, 245))
    d.text((x0, 136 * S), "right on your wrist", font=font("SemiBold", 19), fill=(214, 226, 245))
    pills = ["Nearby stops", "Favorites", "Leave alerts"]
    px, py = x0, 178 * S
    pf = font("Medium", 13)
    layer = Image.new("RGBA", c.size, (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    for p in pills:
        tw = d.textlength(p, font=pf)
        ld.rounded_rectangle((px, py, px + tw + 24 * S, py + 28 * S), radius=14 * S,
                            fill=(255, 255, 255, 30), outline=(255, 255, 255, 90), width=1 * S)
        ld.text((px + 12 * S, py + 4 * S), p, font=pf, fill="white")
        px += tw + 32 * S
    c.alpha_composite(layer)

    # Watches.
    watch(c, shot("emery_02-departures.png", 1.0), 400 * S, 46 * S)
    watch(c, shot("gabbro_05-countdown.png", 0.74), 508 * S, 90 * S, round_face=True, bezel=10)

    c.resize((W, H), Image.LANCZOS).convert("RGB").save(OUT)
    print(os.path.relpath(OUT, ROOT))


if __name__ == "__main__":
    main()
