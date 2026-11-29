#!/usr/bin/env python3
"""Convert Metro Transit's circle-T logo into the app's 25x25 launcher icon.

Usage: python3 tools/logo_icon.py path/to/circlet.png
  (download: https://www.metrotransit.org/media/2eym5uh2/circlet.png,
   from https://www.metrotransit.org/resources/logos/)

Writes resources/images/app_icon_logo.png (color) and app_icon_logo~bw.png (1-bit watches).
The logo is Metro Transit's trademark; their terms ask for approval to use the circle T on its
own. Fine for a personally sideloaded app; switch package.json back to images/app_icon.png
(the original bus icon) before publishing anywhere.
"""
import os
import sys
from PIL import Image

SIZE = 25
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "resources", "images")
RED = (0xFF, 0x00, 0x00)  # Pebble palette red; the closer 0xFF0055 reads as pink on screen


def convert(src):
    logo = Image.open(src).convert("RGBA").resize((SIZE, SIZE), Image.LANCZOS)
    for name, circle in (("app_icon_logo.png", RED), ("app_icon_logo~bw.png", (0, 0, 0))):
        out = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
        for y in range(SIZE):
            for x in range(SIZE):
                r, g, b, a = logo.getpixel((x, y))
                if a < 170:  # trims single stray edge pixels
                    continue
                white = g > 150 and b > 150  # the T; the circle's red has low green/blue
                out.putpixel((x, y), (255, 255, 255, 255) if white else circle + (255,))
        out.save(os.path.join(OUT, name))
    print("Wrote app_icon_logo.png and app_icon_logo~bw.png to", OUT)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    convert(sys.argv[1])
