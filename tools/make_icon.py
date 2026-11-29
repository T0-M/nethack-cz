#!/usr/bin/env python3
"""Draw the nethack-cz icon (flat style, like the stock launcher icons).

Writes assets/icon-256.png (store listing) and assets/nethack-cz.png
(100x100, installed for APPLaunch). Needs Pillow and DejaVu Sans Mono Bold.
"""
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf"
S = 1024  # supersampled canvas

TILE, EDGE = (24, 28, 40), (58, 66, 88)
WALL, FLOOR = (160, 170, 190), (78, 86, 106)
AMBER, GREEN = (255, 176, 0), (92, 222, 112)


def draw():
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    m = 40
    d.rounded_rectangle([m, m, S - m, S - m], radius=150, fill=TILE + (255,), outline=EDGE + (255,), width=18)

    # dungeon room
    x0, y0, x1, y1 = 170, 200, S - 170, S - 200
    lw = 26
    dash, gap = 70, 34
    x = x0
    while x < x1:
        e = min(x + dash, x1)
        d.rounded_rectangle([x, y0 - lw // 2, e, y0 + lw // 2], radius=lw // 2, fill=WALL)
        d.rounded_rectangle([x, y1 - lw // 2, e, y1 + lw // 2], radius=lw // 2, fill=WALL)
        x += dash + gap
    # side walls: dashed too, with a doorway on the right
    door_y = (y0 + y1) // 2
    y = y0 + dash // 2 + gap
    while y + dash <= y1 - gap // 2:
        d.rounded_rectangle([x0 - lw // 2, y, x0 + lw // 2, y + dash], radius=lw // 2, fill=WALL)
        if not (y < door_y + 70 and y + dash > door_y - 70):
            d.rounded_rectangle([x1 - lw // 2, y, x1 + lw // 2, y + dash], radius=lw // 2, fill=WALL)
        y += dash + gap
    # door '+'
    d.rounded_rectangle([x1 - 44, door_y - 12, x1 + 44, door_y + 12], radius=12, fill=AMBER)
    d.rounded_rectangle([x1 - 12, door_y - 44, x1 + 12, door_y + 44], radius=12, fill=AMBER)
    # floor dots
    for yy in range(y0 + 70, y1 - 40, 85):
        for xx in range(x0 + 70, x1 - 40, 85):
            d.ellipse([xx - 9, yy - 9, xx + 9, yy + 9], fill=FLOOR)

    # hero '@' with soft glow
    font = ImageFont.truetype(FONT, 560)
    glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    cx, cy = S // 2 - 75, S // 2 + 10
    gd.text((cx, cy), "@", font=font, fill=AMBER + (150,), anchor="mm")
    glow = glow.filter(ImageFilter.GaussianBlur(28))
    # clear floor behind the glyphs so dots don't show through
    mask = Image.new("L", (S, S), 0)
    md = ImageDraw.Draw(mask)
    md.text((cx, cy), "@", font=font, fill=255, anchor="mm", stroke_width=26)
    fd = ImageFont.truetype(FONT, 250)
    dx, dy = S - 335, S - 330
    md.text((dx, dy), "d", font=fd, fill=255, anchor="mm", stroke_width=20)
    img.paste(Image.new("RGBA", (S, S), TILE + (255,)), (0, 0), mask)
    img.alpha_composite(glow)
    d = ImageDraw.Draw(img)
    d.text((cx, cy), "@", font=font, fill=AMBER, anchor="mm")
    d.text((dx, dy), "d", font=fd, fill=GREEN, anchor="mm")
    return img


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "assets"
    big = draw()
    big.resize((256, 256), Image.LANCZOS).save(f"{out}/icon-256.png")
    big.resize((100, 100), Image.LANCZOS).save(f"{out}/nethack-cz.png")
