// Deep House Radio: a station's HUD icon as the game's texture file. No Windows or game in it, so tests/icon_test.cpp
// can check it.
//
// A radio icon (HUD\HUD_RadioIcon_*.swatchbin in media\ui\textures\Anthem.zip) is 196 x 96 pixels, premultiplied
// alpha, BC7, one mip. Its 4x4 blocks are laid out as the Xbox One GPU tiles them (2D thin): 8x8-block micro tiles
// with address bits x0 y0 x1 y1 x2 y2, 4 pipes (P4_16x16), 8 banks, a 256-byte pipe interleave, padded to a whole
// 64 x 32-block macro tile (32768 bytes). swatchbin() keeps a game icon's header and writes new blocks under it.
//
// The BC7 encoder tries, for every block, mode 6 (one RGBA line, 16 steps), mode 7 (two RGBA lines over each of the
// 64 two-subset partitions, 4 steps each) and modes 4 and 5 (colour and alpha on separate lines), each fitted along
// its principal axis and then by least squares, and keeps the closest. Mode 6 alone can't hold an edge where
// see-through, a dark rim and a bright fill meet in one block; the game's own icons are mostly mode 7 for that
// reason. Its sums are added in the same order as tools/bc7.py's numpy, so both write the same bytes.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace icon {

constexpr int kWidth = 196, kHeight = 96;

namespace detail {

constexpr int kBw = kWidth / 4, kBh = kHeight / 4;   // 49 x 24 blocks
constexpr uint32_t kDataSize = 64 * 32 * 16;         // one padded macro tile of 16-byte blocks

// The two-subset partitions (bit i set: pixel i is in subset 1) and subset 1's anchor pixel, from the BC7 spec.
inline constexpr uint16_t kP2[64] = {
    0xcccc, 0x8888, 0xeeee, 0xecc8, 0xc880, 0xfeec, 0xfec8, 0xec80, 0xc800, 0xffec, 0xfe80, 0xe800, 0xffe8,
    0xff00, 0xfff0, 0xf000, 0xf710, 0x008e, 0x7100, 0x08ce, 0x008c, 0x7310, 0x3100, 0x8cce, 0x088c, 0x3110,
    0x6666, 0x366c, 0x17e8, 0x0ff0, 0x718e, 0x399c, 0xaaaa, 0xf0f0, 0x5a5a, 0x33cc, 0x3c3c, 0x55aa, 0x9696,
    0xa55a, 0x73ce, 0x13c8, 0x324c, 0x3bdc, 0x6996, 0xc33c, 0x9966, 0x0660, 0x0272, 0x04e4, 0x4e40, 0x2720,
    0xc936, 0x936c, 0x39c6, 0x639c, 0x9336, 0x9cc6, 0x817e, 0xe718, 0xccf0, 0x0fcc, 0x7744, 0xee22};
inline constexpr uint8_t kA2[64] = {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
                                    15, 2,  8,  2,  2,  8,  8,  15, 2,  8,  2,  2,  8,  8,  2,  2,
                                    15, 15, 6,  8,  2,  8,  15, 15, 2,  8,  2,  2,  2,  15, 15, 6,
                                    6,  2,  6,  8,  15, 15, 2,  2,  15, 15, 15, 15, 15, 2,  2,  15};
// Interpolation weights (out of 64) for 2-, 3- and 4-bit indices.
inline constexpr int kW2[4] = {0, 21, 43, 64};
inline constexpr int kW3[8] = {0, 9, 18, 27, 37, 46, 55, 64};
inline constexpr int kW4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

// One block's pixels, as integers and as doubles.
struct Block {
    int i[16][4];
    double d[16][4];
};

// One line fitted through some of a block's channels (first channel ch, C of them) and pixels (mask bits).
struct Fit {
    int q0[4], q1[4], p0, p1;   // endpoints as stored, and their p bits
    int c0[4], c1[4];           // the endpoints decoded to 8 bits
    int idx[16];                // each pixel's step (pixels outside the mask: 0)
    long long tot;              // squared error over the masked pixels
};

// Round half to even (numpy's round) whatever the FPU's rounding mode.
inline double round_even(double y) {
    if (std::fabs(y - std::trunc(y)) == 0.5) return 2 * std::round(y / 2);
    return std::round(y);
}

// A dot product over C channels, added as numpy's einsum adds them (two lanes: 0+2, 1+3).
inline double dot(const double* a, const double* b, int C) {
    if (C == 1) return a[0] * b[0];
    if (C == 3) return (a[0] * b[0] + a[2] * b[2]) + a[1] * b[1];
    return (a[0] * b[0] + a[2] * b[2]) + (a[1] * b[1] + a[3] * b[3]);
}

// Endpoint e (C channels, 0..255) to `bits` bits plus a p bit if pbit: the p bit whose decoded colour is closer.
inline void quantize(const double* e, int C, int bits, bool pbit, int* q, int& p, int* c) {
    const int t = bits + pbit, top = (1 << t) - 1, vmax = (1 << bits) - 1;
    double best = 0;
    for (int pp = 0; pp <= int(pbit); ++pp) {
        int qq[4], cc[4];
        double err = 0;
        for (int ch = 0; ch < C; ++ch) {
            const double y = (e[ch] / 255 * top - pp) / (pbit ? 2 : 1);
            const int v = int(std::clamp(round_even(y), 0.0, double(vmax)));
            const int x = pbit ? v * 2 + pp : v;
            qq[ch] = v;
            cc[ch] = t == 8 ? x : (x << (8 - t)) | (x >> (2 * t - 8));   // BC7's bit replication
            const double dd = cc[ch] - e[ch];
            err += dd * dd;
        }
        if (pp == 0 || err < best) {
            best = err;
            p = pp;
            std::memcpy(q, qq, sizeof qq);
            std::memcpy(c, cc, sizeof cc);
        }
    }
}

// The best line through the masked pixels: start from the principal axis's extremes, then three rounds of picking
// steps and solving the endpoints by least squares; keep the round with the least error.
inline Fit fit(const Block& b, int ch0, int C, uint16_t mask, int bits, const int* W, int steps, bool pbit) {
    double px[16][4];
    bool in[16];
    int cnt = 0;
    for (int k = 0; k < 16; ++k) {
        in[k] = (mask >> k) & 1;
        cnt += in[k];
        for (int c = 0; c < C; ++c) px[k][c] = b.d[k][ch0 + c];
    }
    double mean[4], e0[4], e1[4];
    for (int c = 0; c < C; ++c) {
        int s = 0;
        for (int k = 0; k < 16; ++k)
            if (in[k]) s += b.i[k][ch0 + c];
        mean[c] = double(s) / std::max(cnt, 1);
    }
    double cov[4][4] = {};
    for (int k = 0; k < 16; ++k) {
        if (!in[k]) continue;
        double d[4];
        for (int c = 0; c < C; ++c) d[c] = px[k][c] - mean[c];
        for (int i = 0; i < C; ++i)
            for (int j = 0; j < C; ++j) cov[i][j] += d[i] * d[j];
    }
    double v[4];
    for (int c = 0; c < C; ++c) v[c] = 1 / std::sqrt(double(C));
    for (int it = 0; it < 8; ++it) {
        double nv[4], n2 = 0;
        for (int i = 0; i < C; ++i) nv[i] = dot(cov[i], v, C);
        for (int i = 0; i < C; ++i) n2 += nv[i] * nv[i];
        const double n = std::max(std::sqrt(n2), 1e-9);
        for (int i = 0; i < C; ++i) v[i] = nv[i] / n;
    }
    double tmin = 0, tmax = 0;
    bool first = true;
    for (int k = 0; k < 16; ++k) {
        if (!in[k]) continue;
        double d[4];
        for (int c = 0; c < C; ++c) d[c] = px[k][c] - mean[c];
        const double t = dot(d, v, C);
        if (first || t < tmin) tmin = t;
        if (first || t > tmax) tmax = t;
        first = false;
    }
    for (int c = 0; c < C; ++c) {
        e0[c] = std::clamp(mean[c] + tmin * v[c], 0.0, 255.0);
        e1[c] = std::clamp(mean[c] + tmax * v[c], 0.0, 255.0);
    }

    Fit best{};
    for (int r = 0; r < 3; ++r) {
        Fit f{};
        quantize(e0, C, bits, pbit, f.q0, f.p0, f.c0);
        quantize(e1, C, bits, pbit, f.q1, f.p1, f.c1);
        int pal[16][4];
        for (int s = 0; s < steps; ++s)
            for (int c = 0; c < C; ++c) pal[s][c] = ((64 - W[s]) * f.c0[c] + W[s] * f.c1[c] + 32) >> 6;
        for (int k = 0; k < 16; ++k) {
            if (!in[k]) continue;
            int bi = 0, be = 0;
            for (int s = 0; s < steps; ++s) {
                int e = 0;
                for (int c = 0; c < C; ++c) {
                    const int dd = b.i[k][ch0 + c] - pal[s][c];
                    e += dd * dd;
                }
                if (s == 0 || e < be) be = e, bi = s;
            }
            f.idx[k] = bi;
            f.tot += be;
        }
        if (r == 0 || f.tot < best.tot) best = f;
        if (r == 2) break;
        // Least-squares endpoints for these steps: minimise |(1-a) e0 + a e1 - x|^2 over the masked pixels.
        double aa = 0, bb = 0, ab = 0, ax[4] = {}, bx[4] = {};
        for (int k = 0; k < 16; ++k) {
            if (!in[k]) continue;
            const double a = W[f.idx[k]] / 64.0, bw = 1 - a;
            aa += a * a, bb += bw * bw, ab += a * bw;
            for (int c = 0; c < C; ++c) ax[c] += a * px[k][c], bx[c] += bw * px[k][c];
        }
        const double det = aa * bb - ab * ab;
        if (std::fabs(det) > 1e-9)
            for (int c = 0; c < C; ++c) {
                e0[c] = std::clamp((aa * bx[c] - ab * ax[c]) / det, 0.0, 255.0);
                e1[c] = std::clamp((bb * ax[c] - ab * bx[c]) / det, 0.0, 255.0);
            }
    }
    return best;
}

// A 128-bit block written field by field from bit 0.
struct Bits {
    uint8_t b[16] = {};
    int pos = 0;
    void put(unsigned v, int n) {
        for (int i = 0; i < n; ++i, ++pos)
            if ((v >> i) & 1) b[pos >> 3] |= uint8_t(1 << (pos & 7));
    }
};

// Mode 6: pixel 0's index has no top bit, so swap the ends (and flip every index) when it would need one.
inline void pack6(Fit f, uint8_t* out) {
    if (f.idx[0] >= 8) {
        std::swap(f.q0, f.q1), std::swap(f.p0, f.p1);
        for (int& i : f.idx) i = 15 - i;
    }
    Bits w;
    w.put(1 << 6, 7);
    for (int c = 0; c < 4; ++c) w.put(f.q0[c], 7), w.put(f.q1[c], 7);
    w.put(f.p0, 1), w.put(f.p1, 1), w.put(f.idx[0], 3);
    for (int k = 1; k < 16; ++k) w.put(f.idx[k], 4);
    std::memcpy(out, w.b, 16);
}

// Mode 7: each subset's anchor pixel (0, and kA2 for subset 1) has no top index bit.
inline void pack7(int part, Fit s0, Fit s1, uint8_t* out) {
    Fit* s[2] = {&s0, &s1};
    const int anchor[2] = {0, kA2[part]};
    int idx[16];
    for (int k = 0; k < 16; ++k) idx[k] = s[(kP2[part] >> k) & 1]->idx[k];
    for (int j = 0; j < 2; ++j)
        if (idx[anchor[j]] >= 2) {
            std::swap(s[j]->q0, s[j]->q1), std::swap(s[j]->p0, s[j]->p1);
            for (int k = 0; k < 16; ++k)
                if (int((kP2[part] >> k) & 1) == j) idx[k] = 3 - idx[k];
        }
    Bits w;
    w.put(1 << 7, 8), w.put(part, 6);
    for (int c = 0; c < 4; ++c) w.put(s0.q0[c], 5), w.put(s0.q1[c], 5), w.put(s1.q0[c], 5), w.put(s1.q1[c], 5);
    w.put(s0.p0, 1), w.put(s0.p1, 1), w.put(s1.p0, 1), w.put(s1.p1, 1);
    for (int k = 0; k < 16; ++k) w.put(idx[k], k == 0 || k == kA2[part] ? 1 : 2);
    std::memcpy(out, w.b, 16);
}

// Modes 4 and 5, rotation 0: an RGB line and a separate alpha line, each with its own indices. In mode 4 with
// idx_mode 1 the colour takes the 3-bit indices. Pixel 0 of each index set has no top bit.
inline void pack45(int mode, Fit col, Fit alp, int idx_mode, uint8_t* out) {
    int cbits, abits, ctop, atop;
    if (mode == 5)
        cbits = 7, abits = 8, ctop = 3, atop = 3;
    else
        cbits = 5, abits = 6, ctop = idx_mode ? 7 : 3, atop = idx_mode ? 3 : 7;
    for (auto [f, top] : {std::pair{&col, ctop}, std::pair{&alp, atop}})
        if (f->idx[0] > top / 2) {
            std::swap(f->q0, f->q1);
            for (int& i : f->idx) i = top - i;
        }
    Bits w;
    w.put(1 << mode, mode + 1), w.put(0, 2);
    if (mode == 4) w.put(idx_mode, 1);
    for (int c = 0; c < 3; ++c) w.put(col.q0[c], cbits), w.put(col.q1[c], cbits);
    w.put(alp.q0[0], abits), w.put(alp.q1[0], abits);
    const Fit& two = idx_mode ? alp : col;
    const Fit& three = idx_mode ? col : alp;
    const int nb3 = mode == 4 ? 3 : 2;
    w.put(two.idx[0], 1);
    for (int k = 1; k < 16; ++k) w.put(two.idx[k], 2);
    w.put(three.idx[0], nb3 - 1);
    for (int k = 1; k < 16; ++k) w.put(three.idx[k], nb3);
    std::memcpy(out, w.b, 16);
}

// Decoded colour of pixel k on a fitted line.
inline int decoded(const Fit& f, const int* W, int k, int c) {
    return ((64 - W[f.idx[k]]) * f.c0[c] + W[f.idx[k]] * f.c1[c] + 32) >> 6;
}

// Encodes one block; dec gets its decoded pixels.
inline void encode_block(const Block& b, uint8_t* out, int dec[16][4]) {
    const Fit m6 = fit(b, 0, 4, 0xffff, 7, kW4, 16, true);
    if (m6.tot == 0) {   // exact (a flat or see-through block): nothing else can win, and mode 6 wins ties
        for (int k = 0; k < 16; ++k)
            for (int c = 0; c < 4; ++c) dec[k][c] = decoded(m6, kW4, k, c);
        return pack6(m6, out);
    }
    Fit s0[64], s1[64];
    long long best7 = 0;
    int part = 0;
    for (int p = 0; p < 64; ++p) {
        s0[p] = fit(b, 0, 4, uint16_t(~kP2[p]), 5, kW2, 4, true);
        s1[p] = fit(b, 0, 4, kP2[p], 5, kW2, 4, true);
        if (p == 0 || s0[p].tot + s1[p].tot < best7) best7 = s0[p].tot + s1[p].tot, part = p;
    }
    const Fit c5 = fit(b, 0, 3, 0xffff, 7, kW2, 4, false), a5 = fit(b, 3, 1, 0xffff, 8, kW2, 4, false);
    const Fit c42 = fit(b, 0, 3, 0xffff, 5, kW2, 4, false), c43 = fit(b, 0, 3, 0xffff, 5, kW3, 8, false);
    const Fit a42 = fit(b, 3, 1, 0xffff, 6, kW2, 4, false), a43 = fit(b, 3, 1, 0xffff, 6, kW3, 8, false);

    const long long err[5] = {m6.tot, best7, c5.tot + a5.tot, c42.tot + a43.tot, c43.tot + a42.tot};
    const int pick = int(std::min_element(err, err + 5) - err);   // the first of equals, as numpy's argmin
    for (int k = 0; k < 16; ++k) {
        const Fit* s = (kP2[part] >> k) & 1 ? &s1[part] : &s0[part];
        for (int c = 0; c < 4; ++c) {
            switch (pick) {
            case 0: dec[k][c] = decoded(m6, kW4, k, c); break;
            case 1: dec[k][c] = decoded(*s, kW2, k, c); break;
            case 2: dec[k][c] = c < 3 ? decoded(c5, kW2, k, c) : decoded(a5, kW2, k, 0); break;
            case 3: dec[k][c] = c < 3 ? decoded(c42, kW2, k, c) : decoded(a43, kW3, k, 0); break;
            default: dec[k][c] = c < 3 ? decoded(c43, kW3, k, c) : decoded(a42, kW2, k, 0); break;
            }
        }
    }
    switch (pick) {
    case 0: pack6(m6, out); break;
    case 1: pack7(part, s0[part], s1[part], out); break;
    case 2: pack45(5, c5, a5, 0, out); break;
    case 3: pack45(4, c42, a43, 0, out); break;
    default: pack45(4, c43, a42, 1, out); break;
    }
}

// Where block (bx, by) of a 2D-thin-tiled texture bw blocks wide (padded to 64) goes, in blocks.
inline uint32_t tiled_index(uint32_t bx, uint32_t by, uint32_t bw) {
    auto bit = [](uint32_t v, int n) { return (v >> n) & 1; };
    const uint32_t size = 16, lx = bx & 7, ly = by & 7;
    const uint32_t elem =
        (bit(lx, 0) | bit(ly, 0) << 1 | bit(lx, 1) << 2 | bit(ly, 1) << 3 | bit(lx, 2) << 4 | bit(ly, 2) << 5) * size;
    const uint32_t macro = ((by / 32) * (bw / 64) + bx / 64) * (64 * 32 * size) / (4 * 8);
    const uint32_t total = elem + macro;
    const uint32_t pipe = (bit(bx, 3) ^ bit(by, 3) ^ bit(bx, 4)) | (bit(bx, 4) ^ bit(by, 4)) << 1;
    const uint32_t tx = bx / 8 / 4, ty = by / 8;
    const uint32_t bank = (bit(tx, 0) ^ bit(ty, 2)) | (bit(tx, 1) ^ bit(ty, 1) ^ bit(ty, 2)) << 1 |
                          (bit(tx, 2) ^ bit(ty, 0)) << 2;
    return ((total & 255) | pipe << 8 | bank << 10 | (total >> 8) << 13) / size;
}

// Offset of the texture data if tmpl is an FH2 (Grub 1.0) one-texture swatchbin of a 196 x 96 BC7 picture, one mip,
// 2D-thin tiled, with the data size that layout makes; else 0.
inline uint32_t data_offset(const std::vector<uint8_t>& s) {
    auto u16 = [&](size_t o) { return o + 2 <= s.size() ? uint32_t(s[o] | s[o + 1] << 8) : 0xffffffffu; };
    auto u32 = [&](size_t o) { return o + 4 <= s.size() ? u16(o) | u16(o + 2) << 16 : 0xffffffffu; };
    if (s.size() < 40 || std::memcmp(s.data(), "burG\x01\x00", 6) || u16(6) != 1 || std::memcmp(&s[16], "BCXT", 4))
        return 0;
    const uint32_t mcount = u16(22), moff = u32(24), doff = u32(28), dsize = u32(32);
    size_t v = 0;
    for (uint32_t j = 0; j < mcount && !v; ++j) {
        const size_t m = size_t(moff) + 8 * j;
        if (m + 8 > s.size()) return 0;
        if (!std::memcmp(&s[m], "HCXT", 4)) v = m + u16(m + 6);
    }
    if (!v || v + 34 > s.size()) return 0;
    const bool ok = u16(v + 16) == kWidth && u16(v + 18) == kHeight && u16(v + 20) <= 1 && u16(v + 26) <= 1 &&
                    std::max<int>(s[v + 28], 1) == 1 && ((u16(v + 31) >> 5) & 31) == 9 && (s[v + 31] & 3) == 2 &&
                    dsize == kDataSize && size_t(doff) + dsize <= s.size();
    return ok ? doff : 0;
}

}  // namespace detail

// rgba: 196 x 96 pixels, R G B A bytes, straight alpha, rows top to bottom. tmpl: a game radio icon (or one this
// wrote). Returns tmpl with its picture replaced (same size, header kept), or empty if tmpl isn't such a texture.
// mean_err_x100, if given, gets the mean difference per channel between the encoded and the premultiplied picture,
// times 100.
inline std::vector<uint8_t> swatchbin(const uint8_t* rgba, const std::vector<uint8_t>& tmpl,
                                      int* mean_err_x100 = nullptr) {
    using namespace detail;
    const uint32_t doff = data_offset(tmpl);
    if (!doff) return {};
    std::vector<uint8_t> out = tmpl;
    std::memset(&out[doff], 0, kDataSize);
    long long diff = 0;
    for (int by = 0; by < kBh; ++by)
        for (int bx = 0; bx < kBw; ++bx) {
            Block b;
            for (int k = 0; k < 16; ++k) {
                const uint8_t* p = rgba + ((by * 4 + k / 4) * kWidth + bx * 4 + k % 4) * 4;
                const double a = p[3];
                // The game blends icons premultiplied: colour times alpha.
                for (int c = 0; c < 3; ++c) b.i[k][c] = int(std::clamp(p[c] * (a / 255) + 0.5, 0.0, 255.0));
                b.i[k][3] = p[3];
                for (int c = 0; c < 4; ++c) b.d[k][c] = b.i[k][c];
            }
            int dec[16][4];
            encode_block(b, &out[doff + tiled_index(bx, by, 64) * 16], dec);
            for (int k = 0; k < 16; ++k)
                for (int c = 0; c < 4; ++c) diff += std::abs(dec[k][c] - b.i[k][c]);
        }
    if (mean_err_x100) {
        const long long n = 4LL * kWidth * kHeight;
        *mean_err_x100 = int((diff * 100 + n / 2) / n);
    }
    return out;
}

}  // namespace icon
