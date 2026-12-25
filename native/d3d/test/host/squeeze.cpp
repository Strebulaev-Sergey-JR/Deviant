// Makes all kinds of contents shorter and longer again, and feeds the way back with what is broken.
#include "../../src/squeeze.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace gd;

static uint32_t state = 1;
static uint32_t chance() {
    state ^= state << 13;
    state ^= state >> 17;
    return state ^= state << 5;
}

struct Contents {
    const char* name;
    uint32_t stride;
    std::vector<uint8_t> bytes;
    double most;  // of its size may be left
};

static double seconds(std::chrono::steady_clock::time_point since) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count(); }

int main() {
    std::vector<Contents> all;
    constexpr uint32_t SIDE = 1024;
    std::vector<uint8_t> picture(SIDE * SIDE * 4), sprite(SIDE * SIDE * 4), blocks(SIDE * SIDE), noise(700001), nothing(3 << 20);
    for (uint32_t y = 0; y < SIDE; y++)
        for (uint32_t x = 0; x < SIDE; x++) {
            uint8_t* p = &picture[(y * SIDE + x) * 4];
            const float a = std::sin(float(x) / 37) * std::cos(float(y) / 51), b = std::sin(float(x + y) / 90);
            p[0] = uint8_t(128 + 100 * a);
            p[1] = uint8_t(128 + 60 * a + 40 * b);
            p[2] = uint8_t(100 + 80 * b);
            p[3] = 255;
            uint8_t* s = &sprite[(y * SIDE + x) * 4];
            const uint32_t dx = x % 256 - 128, dy = y % 256 - 128;
            if (dx * dx + dy * dy < 3600) memcpy(s, p, 4), s[0] ^= chance() & 3;
        }
    // Two ends of a line and sixteen places on it, as games have them: the ends change slowly.
    for (uint32_t i = 0; i < blocks.size(); i += 8) {
        const uint16_t end = uint16_t(i >> 9), other = uint16_t(end ^ (chance() & 7));
        const uint32_t places = i / 8 % 5 ? chance() & 0x0F0F0F0F : 0;
        memcpy(&blocks[i], &end, 2);
        memcpy(&blocks[i + 2], &other, 2);
        memcpy(&blocks[i + 4], &places, 4);
    }
    for (auto& b : noise) b = uint8_t(chance() >> 9);
    all.push_back({"picture", 4, picture, 0.55});
    all.push_back({"sprite", 4, sprite, 0.25});
    all.push_back({"blocks", 8, blocks, 0.5});
    all.push_back({"noise", 16, noise, 1.001});
    all.push_back({"nothing", 1, nothing, 0.001});
    for (uint32_t size : {0u, 1u, 3u, 4u, 5u, 17u, 262143u, 262144u, 262145u})
        for (uint32_t stride : {1u, 2u, 4u, 8u, 16u}) all.push_back({"piece", stride, std::vector<uint8_t>(picture.begin() + 7, picture.begin() + 7 + size), 9});

    int failed = 0;
    for (auto& c : all) {
        const uint8_t none = 0, *bytes = c.bytes.empty() ? &none : c.bytes.data();
        auto start = std::chrono::steady_clock::now();
        const auto less = squeeze(bytes, c.bytes.size(), c.stride);
        const double there = seconds(start);
        std::vector<uint8_t> back(c.bytes.size() + 1, 0xA5);
        start = std::chrono::steady_clock::now();
        const bool can = spread(less.data(), less.size(), 0, back.data(), c.bytes.size());
        const double again = seconds(start);
        bool good = can && !memcmp(back.data(), bytes, c.bytes.size()) && back.back() == 0xA5;
        if (c.bytes.size() > 262145) good &= double(less.size()) <= double(c.bytes.size()) * c.most;
        // From somewhere in the middle.
        for (int turn = 0; turn < 20 && c.bytes.size() && good; turn++) {
            const size_t from = chance() % c.bytes.size(), size = chance() % (c.bytes.size() - from + 1);
            back.assign(size + 1, 0xA5);
            good = spread(less.data(), less.size(), from, back.data(), size) && !memcmp(back.data(), c.bytes.data() + from, size) && back.back() == 0xA5;
        }
        failed += !good;
        if (c.bytes.size() > 262145 || !good)
            printf("%s %-8s %8zu became %8zu, %4.0f MB/s there and %4.0f back\n", good ? "ok    " : "FAILED", c.name, c.bytes.size(), less.size(), double(c.bytes.size()) / there / 1e6,
                   double(c.bytes.size()) / again / 1e6);
    }
    // Broken in any way it may come out wrong or not at all, but nothing beyond its place is touched: the
    // program is built to notice.
    const std::vector<uint8_t> small(sprite.begin() + 300000, sprite.begin() + 340000);
    const auto less = squeeze(small.data(), small.size(), 4);
    std::vector<uint8_t> back(small.size());
    int refused = 0;
    for (int turn = 0; turn < 20000; turn++) {
        auto broken = less;
        for (uint32_t k = 0; k <= chance() % 4; k++) broken[chance() % broken.size()] ^= uint8_t(1u << (chance() & 7));
        if (chance() % 3 == 0) broken.resize(chance() % broken.size());
        const std::vector<uint8_t> exact(broken);  // no byte more than there is
        refused += !spread(exact.data(), exact.size(), 0, back.data(), back.size());
    }
    printf("%d of 20000 broken ones were refused\n%d failed\n", refused, failed);
    return failed != 0;
}
