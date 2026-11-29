"""Horizon Deep's radio HUD icon: 196 x 96, transparent, in the style of the game's Horizon stations.
usage: python make_icon.py <out.png> [preview.png]
Drawn at 4x and scaled down, so the edges are smooth."""
import math
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

S = 4                      # supersampling
W, H = 196 * S, 96 * S
FONT = r"C:\Windows\Fonts\seguibli.ttf"   # Segoe UI Black Italic

TEAL, VIOLET = (24, 214, 196), (124, 62, 242)


def gradient(w, h, a, b):
    """Left-to-right gradient, a little lighter at the top."""
    g = Image.new("RGBA", (w, h))
    px = g.load()
    for x in range(w):
        t = x / max(1, w - 1)
        c = [int(a[i] + (b[i] - a[i]) * t) for i in range(3)]
        for y in range(h):
            lift = max(0.0, 0.35 - y / h) * 0.6
            px[x, y] = tuple(int(v + (255 - v) * lift) for v in c) + (255,)
    return g


def text_mask(text, font, pos):
    m = Image.new("L", (W, H))
    ImageDraw.Draw(m).text(pos, text, font=font, fill=255)
    return m


def main(out, preview=None):
    big = ImageFont.truetype(FONT, 74 * S)
    small = ImageFont.truetype(FONT, 15 * S)

    # "deep", centred, sitting low; "HORIZON" above its left half, as on Horizon Pulse.
    bx0, by0, bx1, by1 = big.getbbox("deep")
    dx = (W - (bx1 - bx0)) // 2 - bx0
    dy = H - by1 - 9 * S
    deep = text_mask("deep", big, (dx, dy))

    # A sub-bass wave under the word, fading out at its ends.
    wave = Image.new("L", (W, H))
    d = ImageDraw.Draw(wave)
    x0, x1, yc = dx + bx0 + 6 * S, dx + bx1 - 2 * S, H - 6 * S
    pts = [(x, yc + 2.6 * S * math.sin((x - x0) / (9.0 * S))) for x in range(x0, x1)]
    d.line(pts, fill=255, width=int(2.2 * S), joint="curve")
    fade = Image.new("L", (W, H))
    fp = fade.load()
    for x in range(W):
        t = 0.0 if x < x0 or x >= x1 else min(1.0, (x - x0) / (30 * S), (x1 - x) / (30 * S))
        for y in range(H):
            fp[x, y] = int(255 * t)
    wave = Image.composite(wave, Image.new("L", (W, H)), fade)

    shape = Image.composite(Image.new("L", (W, H), 255), wave, deep)
    fill = gradient(W, H, TEAL, VIOLET)
    fill.putalpha(shape)

    # A dark rim and a soft shadow, so it reads over bright skies like the game's icons.
    rim = shape.filter(ImageFilter.MaxFilter(2 * S + 1))
    shadow = shape.filter(ImageFilter.GaussianBlur(3 * S))
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    img.alpha_composite(Image.merge("RGBA", (*[Image.new("L", (W, H), 0)] * 3, shadow.point(lambda v: v * 110 // 255))),
                        (S, 2 * S))
    img.alpha_composite(Image.merge("RGBA", (Image.new("L", (W, H), 14), Image.new("L", (W, H), 12),
                                             Image.new("L", (W, H), 40), rim.point(lambda v: v * 210 // 255))))
    img.alpha_composite(fill)

    # HORIZON, white with the same rim.
    hx = dx + bx0 + 14 * S
    hy = dy + by0 - 19 * S
    hm = text_mask("HORIZON", small, (hx, hy))
    hrim = hm.filter(ImageFilter.MaxFilter(S + 1))
    img.alpha_composite(Image.merge("RGBA", (Image.new("L", (W, H), 14), Image.new("L", (W, H), 12),
                                             Image.new("L", (W, H), 40), hrim.point(lambda v: v * 200 // 255))))
    white = Image.new("RGBA", (W, H), (255, 255, 255, 255))
    white.putalpha(hm)
    img.alpha_composite(white)

    icon = img.resize((W // S, H // S), Image.LANCZOS)
    icon.save(out)
    if preview:   # on the HUD's dark grey and on a bright sky, 3x
        p = Image.new("RGBA", (196 * 2 + 30, 96 + 20), (40, 40, 48, 255))
        sky = Image.new("RGBA", (196, 96), (150, 190, 225, 255))
        p.alpha_composite(icon, (10, 10))
        p.alpha_composite(sky, (196 + 20, 10))
        p.alpha_composite(icon, (196 + 20, 10))
        p.resize((p.width * 3, p.height * 3), Image.NEAREST).save(preview)


if __name__ == "__main__":
    main(*sys.argv[1:])
