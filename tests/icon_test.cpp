// The station icon encoder: icon_test.exe <196 x 96 raw RGBA file> <template swatchbin> <out swatchbin>. Writes the
// icon and prints how long encoding took and its mean error; tools/check_icon.py then checks the file by decoding it.
#undef NDEBUG   // the checks run in a Release build too
#include <cassert>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>

#include "icon.hpp"

static std::vector<uint8_t> read(const char* p) {
    std::ifstream in{p, std::ios::binary};
    return {std::istreambuf_iterator<char>(in), {}};
}

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: icon_test <raw rgba> <template swatchbin> <out swatchbin>\n");
        return 2;
    }
    const std::vector<uint8_t> rgba = read(argv[1]), tmpl = read(argv[2]);
    assert(rgba.size() == size_t(icon::kWidth) * icon::kHeight * 4);

    // A file that isn't a radio icon is refused.
    assert(icon::swatchbin(rgba.data(), {}).empty());
    assert(icon::swatchbin(rgba.data(), std::vector<uint8_t>(tmpl.begin(), tmpl.end() - 1)).empty());
    std::vector<uint8_t> bad = tmpl;
    bad[bad[24]] = 0;   // the metadata list's first tag (the TXCH header's) garbled
    assert(icon::swatchbin(rgba.data(), bad).empty());

    int err = -1;
    const auto t0 = std::chrono::steady_clock::now();
    const std::vector<uint8_t> out = icon::swatchbin(rgba.data(), tmpl, &err);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    assert(out.size() == tmpl.size());
    assert(std::equal(out.begin(), out.begin() + 0x53, tmpl.begin()));
    assert(err >= 0 && err <= 150);
    std::ofstream(argv[3], std::ios::binary).write(reinterpret_cast<const char*>(out.data()), out.size());
    std::printf("encoded in %.1f ms, mean error %d.%02d\n", ms, err / 100, err % 100);
    return 0;
}
