"""Checks a station icon texture against its PNG: decodes the swatchbin and compares it with the PNG premultiplied, as
the game blends it, the way encode_icon.py checks its own output.
usage: python check_icon.py <icon.png> <icon.swatchbin>
Needs J:\\FH2_DEV\\CarPacks\\tools\\swatchbin.py to read the texture."""
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, r"J:\FH2_DEV\CarPacks\tools")
import swatchbin  # noqa: E402


def main(png, sw):
    f = np.asarray(Image.open(png).convert("RGBA")).astype(np.float64)
    f[..., :3] *= f[..., 3:] / 255
    px = (f + 0.5).clip(0, 255).astype(np.uint8)
    dec = np.asarray(swatchbin.decode_fh2(open(sw, "rb").read()).convert("RGBA")).astype(np.float64)
    d = np.abs(dec - px)
    h, w = d.shape[:2]
    worst = d.reshape(h // 4, 4, w // 4, 4, 4).max((1, 3, 4))
    print(f"mean error {d.mean():.2f}, worst pixel {d.max():.0f}, "
          f"blocks off by more than 16: {(worst > 16).sum()} of {worst.size}")
    assert d.mean() <= 1.5 and d.max() <= 64, "the encoding lost too much"


if __name__ == "__main__":
    main(*sys.argv[1:])
