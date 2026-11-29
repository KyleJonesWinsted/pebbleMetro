#!/usr/bin/env python3
"""Build the banners from the store screenshots:

    store/banner.png          720x320   Pebble App Store banner
    store/social-preview.png  1280x640  GitHub social preview (Settings > General)

Run with pebble-tool's Python (it has Pillow), after tools/store_screenshots.py:
    ~/.local/share/uv/tools/pebble-tool/bin/python tools/make_banner.py

The layout is in 720x320 units. The social preview draws it larger with a margin around it, since
GitHub crops the edges in some places.
"""
import os

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SHOTS = os.path.join(ROOT, "store", "screenshots")
FONTS = "/usr/share/fonts/google-noto"
SUPERSAMPLE = 2  # draw at 2x, downsample for smooth edges

NAVY = (0, 26, 64)
NAVY_LIGHT = (10, 52, 110)
LINES = [(0, 83, 160), (0, 129, 69), (247, 148, 29), (237, 28, 36)]  # blue, green, orange, red lines


class Banner:
    def __init__(self, width, height, scale, margin_x=0, margin_y=0):
        self.size = (width, height)
        self.s = scale * SUPERSAMPLE        # pixels per layout unit
        self.ox = margin_x * SUPERSAMPLE    # where layout (0, 0) lands, in pixels
        self.oy = margin_y * SUPERSAMPLE
        self.c = Image.new("RGBA", (width * SUPERSAMPLE, height * SUPERSAMPLE), NAVY + (255,))
        self.d = ImageDraw.Draw(self.c)

    def x(self, v):
        return self.ox + v * self.s

    def y(self, v):
        return self.oy + v * self.s

    def n(self, v):  # a length
        return v * self.s

    def box(self, x0, y0, x1, y1):
        return (self.x(x0), self.y(y0), self.x(x1), self.y(y1))

    def font(self, name, size):
        return ImageFont.truetype(os.path.join(FONTS, "NotoSans-{}.ttf".format(name)), round(self.n(size)))

    def shot(self, name, scale):
        im = Image.open(os.path.join(SHOTS, name)).convert("RGBA")
        im = im.resize((round(self.n(im.width * scale)), round(self.n(im.height * scale))), Image.LANCZOS)
        if name.startswith(("gabbro", "chalk")):  # round screens: clip to the circle
            mask = Image.new("L", im.size, 0)
            ImageDraw.Draw(mask).ellipse((0, 0, im.width - 1, im.height - 1), fill=255)
            im.putalpha(mask)
        return im

    def watch(self, im, x, y, round_face=False, bezel=8):
        """Paste a screenshot at layout (x, y) inside a simple watch body with a soft shadow."""
        px, py = round(self.x(x)), round(self.y(y))
        b = self.n(bezel)
        box = (px - b, py - b, px + im.width + b, py + im.height + b)
        off = self.n(6)
        sbox = tuple(v + off for v in box)
        shadow = Image.new("RGBA", self.c.size, (0, 0, 0, 0))
        sd = ImageDraw.Draw(shadow)
        if round_face:
            sd.ellipse(sbox, fill=(0, 0, 0, 140))
        else:
            sd.rounded_rectangle(sbox, radius=self.n(18), fill=(0, 0, 0, 140))
        self.c.alpha_composite(shadow.filter(ImageFilter.GaussianBlur(self.n(10))))
        body = dict(fill=(28, 30, 36), outline=(70, 74, 84), width=round(self.n(2)))
        if round_face:
            self.d.ellipse(box, **body)
        else:
            self.d.rounded_rectangle(box, radius=self.n(18), **body)
        self.c.alpha_composite(im, (px, py))

    def render(self, out):
        d = self.d
        w, h = self.c.size

        # Soft glow behind the watches.
        glow = Image.new("RGBA", self.c.size, (0, 0, 0, 0))
        ImageDraw.Draw(glow).ellipse(self.box(300, -200, 900, 400), fill=NAVY_LIGHT + (255,))
        self.c.alpha_composite(glow.filter(ImageFilter.GaussianBlur(self.n(90))))

        # Transit-map lines sweeping across the bottom, running off both edges.
        for i, col in enumerate(LINES):
            y = self.y(236 + i * 14)
            rise = self.n(80)
            pts = [(-self.n(20), y), (self.x(250), y), (self.x(330), y - rise), (w + self.n(20), y - rise)]
            d.line(pts, fill=col + (255,), width=round(self.n(7)), joint="curve")
        for x, i in [(110, 0), (200, 2)]:  # stations
            cx, cy, r = self.x(x), self.y(236 + i * 14), self.n(7)
            d.ellipse((cx - r, cy - r, cx + r, cy + r), fill="white", outline=NAVY, width=round(self.n(2)))

        # Text.
        x0 = self.x(36)
        sub = (214, 226, 245)
        d.text((x0, self.y(52)), "MN Metro Bus", font=self.font("ExtraBold", 42), fill="white")
        d.text((x0, self.y(110)), "Live Twin Cities departures", font=self.font("SemiBold", 19), fill=sub)
        d.text((x0, self.y(136)), "right on your wrist", font=self.font("SemiBold", 19), fill=sub)

        # Feature pills, on their own layer so the translucent fill blends.
        layer = Image.new("RGBA", self.c.size, (0, 0, 0, 0))
        ld = ImageDraw.Draw(layer)
        pf = self.font("Medium", 13)
        px, py = x0, self.y(178)
        for p in ["Nearby stops", "Favorites", "Leave alerts"]:
            tw = d.textlength(p, font=pf)
            ld.rounded_rectangle((px, py, px + tw + self.n(24), py + self.n(28)), radius=self.n(14),
                                 fill=(255, 255, 255, 30), outline=(255, 255, 255, 90), width=round(self.n(1)))
            ld.text((px + self.n(12), py + self.n(4)), p, font=pf, fill="white")
            px += tw + self.n(32)
        self.c.alpha_composite(layer)

        # Watches.
        self.watch(self.shot("emery_02-departures.png", 1.0), 400, 46)
        self.watch(self.shot("gabbro_05-countdown.png", 0.74), 508, 90, round_face=True, bezel=10)

        path = os.path.join(ROOT, "store", out)
        self.c.resize(self.size, Image.LANCZOS).convert("RGB").save(path)
        print(os.path.relpath(path, ROOT))


def main():
    Banner(720, 320, 1.0).render("banner.png")
    # 1.6x fills 1152x512; the rest is a 64 px margin on every side.
    Banner(1280, 640, 1.6, margin_x=64, margin_y=64).render("social-preview.png")


if __name__ == "__main__":
    main()
