#!/usr/bin/env python3
"""Draw the main-menu icons (25x25, black on transparent) into resources/images/.

Drawn at 8x and thresholded down so edges stay crisp on 1-bit palettized bitmaps.
The watch recolors them at draw time (black normally, white when the row is highlighted).
"""
import math
import os
from PIL import Image, ImageDraw

SIZE, SS = 25, 8
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "resources", "images")


def canvas():
    img = Image.new("L", (SIZE * SS, SIZE * SS), 0)
    return img, ImageDraw.Draw(img)


def s(*v):
    return [x * SS for x in v]


def save(img, name):
    small = img.resize((SIZE, SIZE), Image.LANCZOS).point(lambda p: 255 if p >= 128 else 0)
    rgba = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    rgba.putalpha(small)
    rgba.save(os.path.join(OUT, name))


def pin():
    img, d = canvas()
    cx, cy, r = 12.5, 9.5, 7.5
    d.ellipse(s(cx - r, cy - r, cx + r, cy + r), fill=255)
    # Lines from the tip tangent to the circle make the teardrop.
    tip_y = 23.5
    a = math.asin(r / (tip_y - cy))
    d.polygon([(cx * SS, tip_y * SS),
               ((cx - r * math.cos(a)) * SS, (cy + r * math.sin(a)) * SS),
               ((cx + r * math.cos(a)) * SS, (cy + r * math.sin(a)) * SS)], fill=255)
    d.ellipse(s(cx - 3, cy - 3, cx + 3, cy + 3), fill=0)
    save(img, "nearby.png")


def route():
    """Start ring top-left, end dot bottom-right, joined by a path that switches back twice."""
    img, d = canvas()
    w = 2.6          # path stroke width
    r = 4.25         # U-turn radius (centerline)
    rows = (4, 12.5, 21)
    left, right = 8, 17

    def hline(y, x0, x1):
        d.rectangle(s(min(x0, x1), y - w / 2, max(x0, x1), y + w / 2), fill=255)

    def uturn(cx, cy, start, end):
        ro, ri = r + w / 2, r - w / 2
        d.pieslice(s(cx - ro, cy - ro, cx + ro, cy + ro), start, end, fill=255)
        d.pieslice(s(cx - ri, cy - ri, cx + ri, cy + ri), start, end, fill=0)

    hline(rows[0], 7, right)
    uturn(right, (rows[0] + rows[1]) / 2, 270, 90)     # right-hand turn
    hline(rows[1], right, left)
    uturn(left, (rows[1] + rows[2]) / 2, 90, 270)      # left-hand turn
    hline(rows[2], left, 18)

    # Start: hollow ring. End: solid dot.
    d.ellipse(s(0.5, 0.5, 7.5, 7.5), fill=255)
    d.ellipse(s(2.6, 2.6, 5.4, 5.4), fill=0)
    d.ellipse(s(17.5, 17.5, 24.5, 24.5), fill=255)
    save(img, "routes.png")


def bus_stop():
    """A bus-stop sign: a panel with a bus cut out of it, on a pole."""
    img, d = canvas()
    d.rounded_rectangle(s(3, 0.5, 22, 15.5), radius=2.5 * SS, fill=255)    # sign panel
    d.rounded_rectangle(s(7, 3, 18, 11.5), radius=1.75 * SS, fill=0)       # bus body (cut out)
    d.rectangle(s(8.6, 4.6, 16.4, 7.6), fill=255)                          # windshield
    d.rectangle(s(8, 11.5, 10.5, 13.5), fill=0)                            # wheels (cut out)
    d.rectangle(s(14.5, 11.5, 17, 13.5), fill=0)
    d.rectangle(s(11.25, 15.5, 13.75, 23), fill=255)                       # pole
    d.rounded_rectangle(s(7.5, 22.5, 17.5, 24.5), radius=0.75 * SS, fill=255)  # base
    save(img, "stops.png")


def live(size=16):
    """Real-time signal: a dot in the bottom-left corner with three arcs radiating up and right."""
    img = Image.new("L", (size * SS, size * SS), 0)
    d = ImageDraw.Draw(img)
    cx, cy = 2.2, size - 2.2          # dot center
    w = 2.1                           # arc thickness
    # Largest arc first: each arc's inner cut-out would erase smaller arcs drawn before it.
    for r in (12.6, 9.4, 6.2):        # arc centerline radii (outer edge stays inside the canvas)
        ro, ri = r + w / 2, r - w / 2
        d.pieslice(s(cx - ro, cy - ro, cx + ro, cy + ro), 270, 360, fill=255)
        d.pieslice(s(cx - ri, cy - ri, cx + ri, cy + ri), 270, 360, fill=0)
        # Round caps at both ends of the arc.
        for ex, ey in ((cx, cy - r), (cx + r, cy)):
            d.ellipse(s(ex - w / 2, ey - w / 2, ex + w / 2, ey + w / 2), fill=255)
    d.ellipse(s(cx - 2.0, cy - 2.0, cx + 2.0, cy + 2.0), fill=255)
    small = img.resize((size, size), Image.LANCZOS).point(lambda p: 255 if p >= 128 else 0)
    rgba = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    rgba.putalpha(small)
    rgba.save(os.path.join(OUT, "live.png"))


def save_sized(img, name, size):
    small = img.resize((size, size), Image.LANCZOS).point(lambda p: 255 if p >= 128 else 0)
    rgba = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    rgba.putalpha(small)
    rgba.save(os.path.join(OUT, name))


def bell():
    """Leave-alert bell for the main menu."""
    img, d = canvas()
    d.ellipse(s(10.5, 0.5, 14.5, 4.5), fill=255)                       # top knob
    d.pieslice(s(5, 3, 20, 18), 180, 360, fill=255)                    # dome
    d.polygon([(x * SS, y * SS) for x, y in [(5, 10.5), (20, 10.5), (21.5, 17), (3.5, 17)]], fill=255)
    d.rounded_rectangle(s(1.5, 16.5, 23.5, 19.5), radius=1.2 * SS, fill=255)  # rim
    d.pieslice(s(9, 17.5, 16, 24.5), 0, 180, fill=255)                 # clapper
    save(img, "bell.png")


def action_icons(size=18):
    """Up / check / down for the leave-alert screen's action bar."""
    for name, pts in (("action_up.png", [(9, 3), (16, 13), (2, 13)]),
                      ("action_down.png", [(2, 5), (16, 5), (9, 15)])):
        img = Image.new("L", (size * SS, size * SS), 0)
        ImageDraw.Draw(img).polygon([(x * SS, y * SS) for x, y in pts], fill=255)
        save_sized(img, name, size)
    img = Image.new("L", (size * SS, size * SS), 0)
    ImageDraw.Draw(img).line([(x * SS, y * SS) for x, y in [(2.5, 9.5), (7, 14), (15.5, 4)]],
                             fill=255, width=int(3.2 * SS), joint="curve")
    save_sized(img, "action_check.png", size)


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    pin()
    route()
    bus_stop()
    live()
    bell()
    action_icons()
    print("Wrote icons to", OUT)
