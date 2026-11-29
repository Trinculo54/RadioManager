// Deep House Radio: how loud a file is, and keeping its peaks in. No Windows or game in it, so tests/station_test.cpp
// can check it.
//
// integrated_lufs is ITU-R BS.1770-4 / EBU R128 integrated loudness, the number ffmpeg's ebur128 filter prints: each
// channel K-weighted (a high shelf, then a high pass, as libebur128 designs them for any sample rate), 400 ms blocks
// every 100 ms, an absolute gate at -70 LUFS and a relative one 10 LU under the gated mean.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace loudness {

// Interleaved 16-bit PCM in, LUFS out (-70 or lower for silence).
inline double integrated_lufs(const int16_t* pcm, std::size_t frames, unsigned channels, unsigned rate) {
    if (!frames || !channels || !rate) return -99;
    const double pi = 3.14159265358979323846;
    // The two K-weighting biquads (b0 b1 b2 a1 a2).
    double K = std::tan(pi * 1681.974450955533 / rate), Q = 0.7071752369554196;
    const double Vh = std::pow(10.0, 3.999843853973347 / 20), Vb = std::pow(Vh, 0.4996667741545416);
    double a0 = 1 + K / Q + K * K;
    const double s[5] = {(Vh + Vb * K / Q + K * K) / a0, 2 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0,
                         2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0};
    K  = std::tan(pi * 38.13547087602444 / rate);
    Q  = 0.5003270373238773;
    a0 = 1 + K / Q + K * K;
    const double h[5] = {1, -2, 1, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0};

    // Mean square per 100 ms step (all channels summed, weight 1 each), then 400 ms blocks of four steps.
    const std::size_t step = rate / 10;
    std::vector<double> steps;
    std::vector<double> z(channels * 4, 0.0);   // per channel: shelf z1 z2, high pass z1 z2
    double acc = 0;
    std::size_t n = 0;
    for (std::size_t f = 0; f < frames; ++f) {
        for (unsigned c = 0; c < channels; ++c) {
            double* st = &z[c * 4];
            const double x = pcm[f * channels + c] / 32768.0;
            const double y = s[0] * x + st[0];   // transposed direct form II
            st[0] = s[1] * x - s[3] * y + st[1];
            st[1] = s[2] * x - s[4] * y;
            const double w = h[0] * y + st[2];
            st[2] = h[1] * y - h[3] * w + st[3];
            st[3] = h[2] * y - h[4] * w;
            acc += w * w;
        }
        if (++n == step) {
            steps.push_back(acc / step);
            acc = 0;
            n   = 0;
        }
    }
    std::vector<double> blocks;
    for (std::size_t i = 3; i < steps.size(); ++i) blocks.push_back((steps[i] + steps[i - 1] + steps[i - 2] + steps[i - 3]) / 4);
    auto lufs = [](double ms) { return ms > 0 ? -0.691 + 10 * std::log10(ms) : -99.0; };
    double sum = 0;
    std::size_t kept = 0;
    for (double b : blocks)
        if (lufs(b) > -70) sum += b, ++kept;
    if (!kept) return -99;
    const double gate = lufs(sum / kept) - 10;
    sum  = 0;
    kept = 0;
    for (double b : blocks)
        if (lufs(b) > -70 && lufs(b) > gate) sum += b, ++kept;
    return kept ? lufs(sum / kept) : -99;
}

// A peak limiter with no look-ahead: the gain drops at once to keep every sample under the ceiling, then recovers over
// about 100 ms. One per stream, fed in order.
struct Limiter {
    float env = 0;
    // Scales the samples by gain, in place.
    void run(int16_t* pcm, std::size_t samples, float gain, unsigned rate) {
        const float ceiling = 0.89f * 32767;   // -1 dBFS
        const float release = std::exp(-1.0f / (0.1f * (rate ? rate : 44100)));
        for (std::size_t i = 0; i < samples; ++i) {
            const float x = pcm[i] * gain, a = std::fabs(x);
            env = a > env ? a : env * release + a * (1 - release);
            const float y = env > ceiling ? x * (ceiling / env) : x;
            pcm[i] = static_cast<int16_t>(std::lrintf(y));
        }
    }
};

} // namespace loudness
