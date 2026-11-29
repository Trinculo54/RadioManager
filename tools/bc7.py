"""A BC7 encoder good enough for UI icons: every block tries mode 6 (one RGBA line, 16 steps) and mode 7 (two RGBA
lines over any of the 64 two-subset partitions, 4 steps each), with least-squares endpoints, and keeps the closest.
Mode 6 alone can't hold an edge where see-through, a dark rim and a bright fill meet in one 4x4 block: that made the
first icon's edges blocky. The game's own radio icons are mostly mode 7 for the same reason.

encode(rgba) takes (H, W, 4) uint8 pixels, H and W multiples of 4, and returns the blocks in row order (bytes)."""
import numpy as np

# The two-subset partitions (bit i set: pixel i is in subset 1) and subset 1's anchor pixel, from the BC7 spec;
# checked against Pillow's BC7 decoder.
P2 = [0xcccc, 0x8888, 0xeeee, 0xecc8, 0xc880, 0xfeec, 0xfec8, 0xec80, 0xc800, 0xffec, 0xfe80, 0xe800, 0xffe8, 0xff00,
      0xfff0, 0xf000, 0xf710, 0x008e, 0x7100, 0x08ce, 0x008c, 0x7310, 0x3100, 0x8cce, 0x088c, 0x3110, 0x6666, 0x366c,
      0x17e8, 0x0ff0, 0x718e, 0x399c, 0xaaaa, 0xf0f0, 0x5a5a, 0x33cc, 0x3c3c, 0x55aa, 0x9696, 0xa55a, 0x73ce, 0x13c8,
      0x324c, 0x3bdc, 0x6996, 0xc33c, 0x9966, 0x0660, 0x0272, 0x04e4, 0x4e40, 0x2720, 0xc936, 0x936c, 0x39c6, 0x639c,
      0x9336, 0x9cc6, 0x817e, 0xe718, 0xccf0, 0x0fcc, 0x7744, 0xee22]
A2 = [15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
      15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15]
SUBSET = np.array([[(m >> i) & 1 for i in range(16)] for m in P2], np.int64)   # (64, 16)

W4 = np.array([0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64], np.float64)
W2 = np.array([0, 21, 43, 64], np.float64)
W3 = np.array([0, 9, 18, 27, 37, 46, 55, 64], np.float64)


def _quantize(e, bits, pbit=True):
    """Endpoints (..., c) in 0..255 -> (values of `bits` bits, p bit (0 without one), the 8-bit colour they decode
    to); with a p bit, the closer of the two."""
    t = bits + pbit
    top = (1 << t) - 1
    best = None
    for p in ((0, 1) if pbit else (0,)):
        v = np.clip(np.round((e / 255 * top - p) / (2 if pbit else 1)), 0, (1 << bits) - 1)
        x = v * 2 + p if pbit else v
        c = x if t == 8 else np.floor(x * (1 << (8 - t)) + x / (1 << (2 * t - 8)))   # (x << (8-t)) | (x >> (2t-8))
        err = ((c - e) ** 2).sum(-1)
        cand = (v, np.full(err.shape, p), c, err)
        if best is None:
            best = cand
        else:
            k = err < best[3]
            best = tuple(np.where(k[..., None] if a.ndim > k.ndim else k, a, b) for a, b in zip(cand, best))
    return best[0].astype(np.int64), best[1].astype(np.int64), best[2]


def _fit(px, mask, bits, weights, rounds=3, pbit=True):
    """The best line through the masked pixels of each problem: px (..., 16, 4), mask (..., 16) of 0/1.
    -> (q0, q1, p0, p1, idx, err) with endpoints of `bits` bits and indices into `weights` (out of 64)."""
    m = mask[..., None].astype(np.float64)
    cnt = np.maximum(m.sum(-2), 1)
    mean = (px * m).sum(-2) / cnt
    d = (px - mean[..., None, :]) * m
    cov = np.einsum('...ki,...kj->...ij', d, d)
    v = np.full(mean.shape, 1 / np.sqrt(mean.shape[-1]))
    for _ in range(8):
        v = np.einsum('...ij,...j->...i', cov, v)
        v /= np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)
    t = np.einsum('...ki,...i->...k', px - mean[..., None, :], v)
    big = 1e9 * (1 - mask)
    e0 = np.clip(mean + (t + big).min(-1)[..., None] * v, 0, 255)
    e1 = np.clip(mean + (t - big).max(-1)[..., None] * v, 0, 255)
    w = weights / 64
    best = None
    for r in range(rounds):
        q0, p0, c0 = _quantize(e0, bits, pbit)
        q1, p1, c1 = _quantize(e1, bits, pbit)
        pal = np.floor(((64 - weights)[:, None] * c0[..., None, :] + weights[:, None] * c1[..., None, :] + 32) / 64)
        err = ((px[..., :, None, :] - pal[..., None, :, :]) ** 2).sum(-1)     # (..., 16, steps)
        idx = err.argmin(-1)
        tot = (np.take_along_axis(err, idx[..., None], -1)[..., 0] * mask).sum(-1)
        cand = (q0, q1, p0, p1, idx, tot)
        if best is None:
            best = cand
        else:
            t_ = tot < best[5]
            best = tuple(np.where(t_.reshape(t_.shape + (1,) * (a.ndim - t_.ndim)), a, b) for a, b in zip(cand, best))
        if r == rounds - 1:
            break
        # least-squares endpoints for these indices: minimise |(1-a) e0 + a e1 - x|^2 over the masked pixels
        a = w[idx] * mask
        b = (1 - w[idx]) * mask
        aa, bb, ab = (a * a).sum(-1), (b * b).sum(-1), (a * b).sum(-1)
        ax = (a[..., None] * px).sum(-2)
        bx = (b[..., None] * px).sum(-2)
        det = aa * bb - ab * ab
        ok = np.abs(det) > 1e-9
        sd = np.where(ok, det, 1)[..., None]
        n0 = np.clip((aa[..., None] * bx - ab[..., None] * ax) / sd, 0, 255)
        n1 = np.clip((bb[..., None] * ax - ab[..., None] * bx) / sd, 0, 255)
        e0 = np.where(ok[..., None], n0, e0)
        e1 = np.where(ok[..., None], n1, e1)
    return best


def _bits(fields):
    v, pos = 0, 0
    for val, n in fields:
        v |= (int(val) & ((1 << n) - 1)) << pos
        pos += n
    assert pos == 128, pos
    return v.to_bytes(16, 'little')


def _mode6(q0, q1, p0, p1, idx):
    if idx[0] >= 8:                       # pixel 0's index has no top bit
        q0, q1, p0, p1, idx = q1, q0, p1, p0, 15 - idx
    f = [(1 << 6, 7)]
    for ch in range(4):
        f += [(q0[ch], 7), (q1[ch], 7)]
    f += [(p0, 1), (p1, 1), (idx[0], 3)] + [(i, 4) for i in idx[1:]]
    return _bits(f)


def _mode7(part, q0, q1, p0, p1, idx):
    """q0, q1 (2 subsets, 4), p0, p1 (2,), idx (16,) of 2 bits."""
    q0, q1, p0, p1, idx = q0.copy(), q1.copy(), p0.copy(), p1.copy(), idx.copy()
    sub = SUBSET[part]
    for s, anchor in ((0, 0), (1, A2[part])):
        if idx[anchor] >= 2:
            q0[s], q1[s] = q1[s].copy(), q0[s].copy()
            p0[s], p1[s] = p1[s], p0[s]
            idx[sub == s] = 3 - idx[sub == s]
    f = [(1 << 7, 8), (part, 6)]
    for ch in range(4):
        f += [(q0[0][ch], 5), (q1[0][ch], 5), (q0[1][ch], 5), (q1[1][ch], 5)]
    f += [(p0[0], 1), (p1[0], 1), (p0[1], 1), (p1[1], 1)]
    for i in range(16):
        f.append((idx[i], 1 if i in (0, A2[part]) else 2))
    return _bits(f)


def _anchored(q0, q1, idx, top):
    """Pixel 0's index has no top bit: swap the ends (and flip the indices) where it would need one."""
    if idx[0] > top // 2:
        return q1, q0, top - idx
    return q0, q1, idx


def _mode45(mode, col, alp, idx_mode=0):
    """Modes 4 and 5: an RGB line and a separate alpha line, each with its own indices (rotation 0). col and alp
    are (q0, q1, idx) of the colour and alpha fits; in mode 4 with idx_mode 1 the colour takes the 3-bit indices."""
    if mode == 5:
        cbits, abits, ctop, atop = 7, 8, 3, 3
    else:
        cbits, abits = 5, 6
        ctop, atop = (7, 3) if idx_mode else (3, 7)
    c0, c1, ci = _anchored(*col, ctop)
    a0, a1, ai = _anchored(alp[0][0], alp[1][0], alp[2], atop)
    f = [(1 << mode, mode + 1), (0, 2)] + ([(idx_mode, 1)] if mode == 4 else [])
    for ch in range(3):
        f += [(c0[ch], cbits), (c1[ch], cbits)]
    f += [(a0, abits), (a1, abits)]
    two, three = (ai, ci) if idx_mode else (ci, ai)
    for ix, top in ((two, 3), (three, 7 if mode == 4 else 3)):
        nb = top.bit_length()
        f += [(ix[0], nb - 1)] + [(i, nb) for i in ix[1:]]
    return _bits(f)


def encode(rgba, stats=None):
    h, w = rgba.shape[:2]
    px = rgba.reshape(h // 4, 4, w // 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 4).astype(np.float64)
    n = len(px)
    ones = np.ones((n, 16))
    cands = []                                     # (sse per block, packer for block b)
    m6 = _fit(px, ones, 7, W4)
    cands.append((m6[5], lambda b: _mode6(m6[0][b], m6[1][b], m6[2][b], m6[3][b], m6[4][b])))

    # mode 7: every block x partition x subset at once
    p7 = np.broadcast_to(px[:, None, None], (n, 64, 2, 16, 4))
    mask = np.broadcast_to(np.stack([1 - SUBSET, SUBSET], 1)[None].astype(np.float64), (n, 64, 2, 16))
    q0, q1, p0, p1, idx, err = _fit(p7, mask, 5, W2)
    tot7 = err.sum(-1)                                                          # (n, 64)
    part = tot7.argmin(1)

    def pack7(b):
        k = part[b]
        ix = np.where(SUBSET[k] == 1, idx[b, k, 1], idx[b, k, 0])
        return _mode7(k, q0[b, k], q1[b, k], p0[b, k], p1[b, k], ix)
    cands.append((tot7[np.arange(n), part], pack7))

    # modes 5 and 4: colour and alpha apart, which holds white, a dark rim and see-through in one block
    rgb, a = px[..., :3], px[..., 3:]
    fits = {}
    for key, ch, bits, wts in (('c5', rgb, 7, W2), ('a5', a, 8, W2), ('c4_2', rgb, 5, W2), ('c4_3', rgb, 5, W3),
                               ('a4_2', a, 6, W2), ('a4_3', a, 6, W3)):
        fits[key] = _fit(ch, ones, bits, wts, pbit=False)
    for mode, cf, af, im in ((5, 'c5', 'a5', 0), (4, 'c4_2', 'a4_3', 0), (4, 'c4_3', 'a4_2', 1)):
        c, al = fits[cf], fits[af]
        cands.append((c[5] + al[5], lambda b, mode=mode, c=c, al=al, im=im:
                      _mode45(mode, (c[0][b], c[1][b], c[4][b]), (al[0][b], al[1][b], al[4][b]), im)))

    errs = np.stack([e for e, _ in cands], 1)
    pick = errs.argmin(1)
    out = []
    for b in range(n):
        blk = cands[pick[b]][1](b)
        out.append(blk)
        if stats is not None:
            m = (blk[0] & -blk[0]).bit_length() - 1
            stats[m] = stats.get(m, 0) + 1
    return b''.join(out)
