"""Horizon Deep's icon PNG (straight alpha, 196 x 96) -> the game's radio icon texture: BC7, premultiplied, tiled,
under the header of a game radio icon (or of our own earlier one, which has the same header).
usage: python encode_icon.py <icon.png> <template.swatchbin> <out.swatchbin>
Needs J:\\FH2_DEV\\CarPacks\\tools\\swatchbin.py for the texture layout. Checks its own output by decoding it."""
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, r"J:\FH2_DEV\CarPacks\tools")
import bc7  # noqa: E402
import swatchbin  # noqa: E402


def main(png, template, out):
    f = np.asarray(Image.open(png).convert("RGBA")).astype(np.float64)
    f[..., :3] *= f[..., 3:] / 255
    px = (f + 0.5).clip(0, 255).astype(np.uint8)
    stats = {}
    swatchbin.encode_bc7 = lambda p: bc7.encode(p, stats)
    tmpl = open(template, "rb").read()
    sw = swatchbin.encode_fh2([px], tmpl)
    assert sw[:0x53] == tmpl[:0x53] and len(sw) == len(tmpl)

    # self-check: the decoded texture is close to the premultiplied source everywhere
    dec = np.asarray(swatchbin.decode_fh2(sw).convert("RGBA")).astype(np.float64)
    d = np.abs(dec - px)
    h, w = d.shape[:2]
    worst = d.reshape(h // 4, 4, w // 4, 4, 4).max((1, 3, 4))
    print(f"modes {stats}; mean error {d.mean():.2f}, worst pixel {d.max():.0f}, "
          f"blocks off by more than 16: {(worst > 16).sum()} of {worst.size}")
    # the mode-6-only encoder's icon (blocky rims in game) was mean 2.98, worst 114; this one is 1.16, 56
    assert d.mean() <= 1.5 and d.max() <= 64, "the encoding lost too much"
    open(out, "wb").write(sw)


if __name__ == "__main__":
    main(*sys.argv[1:])
