// Pictures as blocks of 4x4 texels, and a plain encoder that makes BC1-BC5 and BC7 blocks of them the
// way tools of games do: every kind of block is tried, and the one that comes closest is taken.
#pragma once

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace test {

using Color = std::array<float, 4>;  // 0 to 255
using Tile = std::array<Color, 16>;

inline uint32_t noise(uint32_t n) {
    n = (n ^ 61) ^ (n >> 16);
    n *= 9;
    n ^= n >> 4;
    n *= 0x27d4eb2d;
    return n ^ n >> 15;
}

inline float soft(float x, float y) {
    auto at = [](int x, int y) { return float(noise(uint32_t(x * 7919 + y * 104729)) & 255) / 255; };
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    float fx = x - float(ix), fy = y - float(iy);
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    return (at(ix, iy) * (1 - fx) + at(ix + 1, iy) * fx) * (1 - fy) + (at(ix, iy + 1) * (1 - fx) + at(ix + 1, iy + 1) * fx) * fy;
}

enum Picture { Landscape, Drawing, Sprite, Slopes, Pictures };
inline const char* const kPictures[] = {"landscape", "drawing", "sprite", "slopes"};

inline Color paint(Picture kind, float x, float y) {
    Color c{0, 0, 0, 255};
    auto between = [](float v) { return std::fmax(0.0f, std::fmin(1.0f, v)); };
    if (kind == Landscape) {
        const float big = soft(x / 60, y / 60), mid = soft(x / 13 + 50, y / 13), fine = soft(x / 3, y / 3 + 90);
        c = {40 + big * 120 + mid * 40 + fine * 20, 60 + big * 90 + mid * 50 + fine * 20, 90 + (1 - big) * 100 + mid * 20 + fine * 15, 255};
    } else if (kind == Drawing) {
        // Flat colours with thin dark outlines, smooth at the edges.
        const float r = std::hypot(std::fmod(x, 97.0f) - 48, std::fmod(y, 83.0f) - 41), ink = between(2.5f - std::fabs(r - 30)), in = between(30.5f - r);
        const int which = int(x / 97) * 3 + int(y / 83);
        for (int k = 0; k < 3; k++) {
            const float fill = float(noise(uint32_t(which * 3 + k)) & 255), ground = 180 - 30 * float(k) + y / 10;
            c[size_t(k)] = (fill * in + ground * (1 - in)) * (1 - ink) + 15 * ink;
        }
    } else if (kind == Sprite) {
        const float r = std::hypot(std::fmod(x, 60.0f) - 30, std::fmod(y, 60.0f) - 30), shade = soft(x / 20, y / 20);
        c = {200 * shade + 30, 120 * shade + 60, 60 + 40 * shade, 255 * between((25 - r) / 6)};
        if (c[3] == 0) c = {0, 0, 0, 0};
    } else {
        // Which way a surface faces.
        const float a = soft(x / 40, y / 40) * 1.6f - 0.8f, b = soft(x / 40 + 77, y / 40 + 33) * 1.2f - 0.6f;
        c = {127.5f + a * 127.5f, 127.5f + b * 127.5f, 127.5f + std::sqrt(std::fmax(0.0f, 1 - a * a - b * b)) * 127.5f, 255};
    }
    for (float& v : c) v = std::round(std::fmax(0.0f, std::fmin(255.0f, v)));
    return c;
}

inline Tile tile(Picture kind, uint32_t x, uint32_t y) {
    Tile t;
    for (uint32_t i = 0; i < 16; i++) t[i] = paint(kind, float(x * 4 + i % 4), float(y * 4 + i / 4));
    return t;
}

// The ends of the line that runs closest to some of the texels, by the first [channels] of them.
inline void line(const Tile& t, uint32_t which, int channels, Color* a, Color* b) {
    Color middle{};
    float count = 0;
    for (uint32_t i = 0; i < 16; i++)
        if (which >> i & 1) {
            for (int c = 0; c < channels; c++) middle[size_t(c)] += t[i][size_t(c)];
            count++;
        }
    for (float& v : middle) v /= std::max(count, 1.0f);
    float spread[4][4] = {};
    for (uint32_t i = 0; i < 16; i++)
        if (which >> i & 1)
            for (int c = 0; c < channels; c++)
                for (int k = 0; k < channels; k++) spread[c][k] += (t[i][size_t(c)] - middle[size_t(c)]) * (t[i][size_t(k)] - middle[size_t(k)]);
    Color along{};
    int widest = 0;
    for (int c = 1; c < channels; c++)
        if (spread[c][c] > spread[widest][widest]) widest = c;
    for (int c = 0; c < channels; c++) along[size_t(c)] = spread[widest][c];
    for (int n = 0; n < 8; n++) {
        Color next{};
        float size = 1e-9f;
        for (int c = 0; c < channels; c++) {
            for (int k = 0; k < channels; k++) next[size_t(c)] += spread[c][k] * along[size_t(k)];
            size = std::max(size, std::fabs(next[size_t(c)]));
        }
        for (float& v : next) v /= size;
        along = next;
    }
    float size = 0, low = 0, high = 0;
    for (float v : along) size += v * v;
    for (uint32_t i = 0; i < 16 && size > 0; i++)
        if (which >> i & 1) {
            float at = 0;
            for (int c = 0; c < channels; c++) at += (t[i][size_t(c)] - middle[size_t(c)]) * along[size_t(c)] / size;
            low = std::min(low, at);
            high = std::max(high, at);
        }
    for (size_t c = 0; c < 4; c++) {
        (*a)[c] = std::fmax(0.0f, std::fmin(255.0f, middle[c] + along[c] * low));
        (*b)[c] = std::fmax(0.0f, std::fmin(255.0f, middle[c] + along[c] * high));
    }
}

class Bits {
public:
    explicit Bits(uint8_t* to, uint32_t at = 0) : to_(to), at_(at) {}
    void put(uint32_t value, uint32_t count) {
        for (uint32_t i = 0; i < count; i++, at_++) to_[at_ / 8] = uint8_t(to_[at_ / 8] | (value >> i & 1) << at_ % 8);
    }

private:
    uint8_t* to_;
    uint32_t at_;
};

// BC1, or the colours of BC2 and BC3. With [holes] texels of little opacity are see-through.
inline void encodeColors(const Tile& t, bool holes, uint8_t* out) {
    uint32_t solid = 0;
    for (uint32_t i = 0; i < 16; i++) solid |= uint32_t(!holes || t[i][3] >= 128) << i;
    Color a, b;
    line(t, solid, 3, &a, &b);
    auto pack = [](const Color& c) {
        return uint32_t(std::lround(c[0] * 31 / 255) << 11 | std::lround(c[1] * 63 / 255) << 5 | std::lround(c[2] * 31 / 255));
    };
    uint32_t first = pack(a), last = pack(b);
    const bool three = solid != 0xffff;
    if (three ? first > last : first < last) std::swap(first, last);
    auto full = [](uint32_t c) {
        const uint32_t r = c >> 11, g = c >> 5 & 63, b = c & 31;
        return Color{float(r << 3 | r >> 2), float(g << 2 | g >> 4), float(b << 3 | b >> 2), 255};
    };
    Color palette[4] = {full(first), full(last)};
    const bool even = first <= last;
    for (size_t c = 0; c < 3; c++) {
        palette[2][c] = even ? (palette[0][c] + palette[1][c]) / 2 : (2 * palette[0][c] + palette[1][c]) / 3;
        palette[3][c] = (palette[0][c] + 2 * palette[1][c]) / 3;
    }
    uint32_t indices = 0;
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t best = 3;
        float least = 1e9f;
        for (uint32_t k = 0; k < (even ? 3u : 4u) && (solid >> i & 1); k++) {
            float off = 0;
            for (size_t c = 0; c < 3; c++) off += (t[i][c] - palette[k][c]) * (t[i][c] - palette[k][c]);
            if (off < least) least = off, best = k;
        }
        indices |= best << 2 * i;
    }
    std::memset(out, 0, 8);
    Bits to(out);
    to.put(first, 16);
    to.put(last, 16);
    to.put(indices, 32);
}

// BC4, or the opacity of BC3. Numbers from -127 to 127 with [sign], else from 0 to 255.
inline void encodeNumbers(const std::array<float, 16>& v, bool sign, uint8_t* out) {
    const float floor = sign ? -127 : 0, ceiling = sign ? 127 : 255;
    float best = 1e30f;
    uint8_t made[8] = {};
    for (int way = 0; way < 2; way++) {
        // Eight even steps, or six beside the ends of the whole range.
        float low = ceiling, high = floor;
        for (float x : v)
            if (way == 0 || (x > floor && x < ceiling)) low = std::min(low, x), high = std::max(high, x);
        if (low > high) low = high = v[0];
        if (way == 0 && low == high) continue;
        const float first = way ? low : high, last = way ? high : low;
        float palette[8] = {first, last};
        for (int i = 2; i < 8; i++)
            palette[i] = way ? (i == 6 ? floor : i == 7 ? ceiling : (float(6 - i) * first + float(i - 1) * last) / 5)
                             : (float(8 - i) * first + float(i - 1) * last) / 7;
        uint8_t block[8] = {};
        Bits to(block);
        to.put(uint32_t(int(first)) & 255, 8);
        to.put(uint32_t(int(last)) & 255, 8);
        float error = 0;
        for (float x : v) {
            uint32_t took = 0;
            for (uint32_t k = 1; k < 8; k++)
                if (std::fabs(palette[k] - x) < std::fabs(palette[took] - x)) took = k;
            error += (palette[took] - x) * (palette[took] - x);
            to.put(took, 3);
        }
        if (error < best) best = error, std::memcpy(made, block, 8);
    }
    std::memcpy(out, made, 8);
}

inline const uint32_t kShapes2[64] = {
#include "../partitions2.inc"
};
inline const uint32_t kShapes3[64] = {
#include "../partitions3.inc"
};
inline const uint32_t kAnchor2[64] = {
#include "../anchor2.inc"
};
inline const uint32_t kAnchor3a[64] = {
#include "../anchor3a.inc"
};
inline const uint32_t kAnchor3b[64] = {
#include "../anchor3b.inc"
};

struct Mode7 {
    uint32_t subsets, shapeBits, rotationBits, choiceBits, colorBits, alphaBits, ownBits, sharedBits, indexBits, secondBits;
};
inline const Mode7 kModes7[8] = {{3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0},
                                 {2, 6, 0, 0, 7, 0, 1, 0, 2, 0}, {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2},
                                 {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0}};

inline float weight7(uint32_t index, uint32_t bits) {
    static const float w2[] = {0, 21, 43, 64}, w3[] = {0, 9, 18, 27, 37, 46, 55, 64},
                       w4[] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    return (bits == 2 ? w2 : bits == 3 ? w3 : w4)[index] / 64;
}

// One way to write a BC7 block; returns how far it is off.
inline float encode7(const Tile& picture, uint32_t mode, uint32_t shape, uint32_t rotation, uint8_t* out) {
    const Mode7& m = kModes7[mode];
    Tile t = picture;
    if (rotation)
        for (Color& c : t) std::swap(c[rotation - 1], c[3]);
    uint32_t on[16], anchors[3] = {0, 0, 0};
    for (uint32_t i = 0; i < 16; i++) on[i] = m.subsets == 1 ? 0 : m.subsets == 2 ? kShapes2[shape] >> i & 1 : kShapes3[shape] >> 2 * i & 3;
    if (m.subsets == 2) anchors[1] = kAnchor2[shape];
    if (m.subsets == 3) anchors[1] = kAnchor3a[shape], anchors[2] = kAnchor3b[shape];

    const uint32_t extra = m.ownBits + m.sharedBits;
    uint32_t codes[6][4] = {}, low[6] = {};
    Color ends[6];
    for (uint32_t s = 0; s < m.subsets; s++) {
        uint32_t which = 0;
        for (uint32_t i = 0; i < 16; i++) which |= uint32_t(on[i] == s) << i;
        Color wish[2];
        line(t, which, m.alphaBits && !m.secondBits ? 4 : 3, &wish[0], &wish[1]);
        if (m.secondBits) {
            wish[0][3] = 255, wish[1][3] = 0;
            for (const Color& c : t) wish[0][3] = std::min(wish[0][3], c[3]), wish[1][3] = std::max(wish[1][3], c[3]);
        }
        auto count = [&](uint32_t e, uint32_t bit) {
            float off = 0;
            for (uint32_t c = 0; c < 4; c++) {
                const uint32_t bits = c < 3 ? m.colorBits : m.alphaBits, all = bits + extra;
                if (!bits) {
                    ends[2 * s + e][c] = 255;
                    continue;
                }
                float least = 1e9f;
                for (uint32_t code = 0; code < 1u << bits; code++) {
                    uint32_t v = extra ? code << 1 | bit : code;
                    v <<= 8 - all;
                    v |= v >> all;
                    if (std::fabs(float(v) - wish[e][c]) >= least) continue;
                    least = std::fabs(float(v) - wish[e][c]);
                    codes[2 * s + e][c] = code;
                    ends[2 * s + e][c] = float(v);
                }
                off += least * least;
            }
            return off;
        };
        if (m.ownBits) {
            for (uint32_t e = 0; e < 2; e++) {
                low[2 * s + e] = count(e, 1) < count(e, 0);
                count(e, low[2 * s + e]);
            }
        } else {
            const float zero = count(0, 0) + count(1, 0), one = extra ? count(0, 1) + count(1, 1) : 1e9f;
            low[2 * s] = low[2 * s + 1] = one < zero;
            count(0, low[2 * s]);
            count(1, low[2 * s]);
        }
    }

    uint32_t first[16], second[16] = {};
    float error = 0;
    auto choose = [&](uint32_t bits, bool colors, bool opacity, uint32_t* indices) {
        for (uint32_t i = 0; i < 16; i++) {
            float least = 1e30f;
            for (uint32_t k = 0; k < 1u << bits; k++) {
                float off = 0;
                for (uint32_t c = colors ? 0 : 3; c < (opacity ? 4u : 3u); c++) {
                    const Color &a = ends[2 * on[i]], &b = ends[2 * on[i] + 1];
                    const float d = a[c] + (b[c] - a[c]) * weight7(k, bits) - t[i][c];
                    off += d * d;
                }
                if (off < least) least = off, indices[i] = k;
            }
            error += least;
        }
    };
    auto turn = [&](uint32_t bits, uint32_t* indices, uint32_t s, uint32_t from, uint32_t to) {
        if (!(indices[anchors[s]] >> (bits - 1))) return;
        for (uint32_t i = 0; i < 16; i++)
            if (on[i] == s) indices[i] = (1u << bits) - 1 - indices[i];
        for (uint32_t c = from; c < to; c++) std::swap(codes[2 * s][c], codes[2 * s + 1][c]);
        if (from == 0) std::swap(low[2 * s], low[2 * s + 1]);
    };
    if (m.secondBits) {
        choose(m.indexBits, true, false, first);
        choose(m.secondBits, false, true, second);
        turn(m.indexBits, first, 0, 0, 3);
        turn(m.secondBits, second, 0, 3, 4);
    } else {
        choose(m.indexBits, true, true, first);
        for (uint32_t s = 0; s < m.subsets; s++) turn(m.indexBits, first, s, 0, 4);
    }

    std::memset(out, 0, 16);
    Bits to(out);
    to.put(1u << mode, mode + 1);
    to.put(shape, m.shapeBits);
    to.put(rotation, m.rotationBits);
    to.put(0, m.choiceBits);
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t e = 0; e < 2 * m.subsets; e++) to.put(codes[e][c], c < 3 ? m.colorBits : m.alphaBits);
    if (m.ownBits)
        for (uint32_t e = 0; e < 2 * m.subsets; e++) to.put(low[e], 1);
    if (m.sharedBits)
        for (uint32_t s = 0; s < m.subsets; s++) to.put(low[2 * s], 1);
    for (uint32_t i = 0; i < 16; i++) to.put(first[i], m.indexBits - (i == anchors[on[i]] ? 1 : 0));
    if (m.secondBits)
        for (uint32_t i = 0; i < 16; i++) to.put(second[i], m.secondBits - (i == 0 ? 1 : 0));
    return error;
}

inline void encodeBlock(VkFormat format, const Tile& t, uint8_t* out) {
    auto numbers = [&](size_t channel, bool sign, uint8_t* to) {
        std::array<float, 16> v;
        for (size_t i = 0; i < 16; i++) v[i] = sign ? std::fmax(-127.0f, t[i][channel] - 128) : t[i][channel];
        encodeNumbers(v, sign, to);
    };
    switch (format) {
    case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
    case VK_FORMAT_BC1_RGB_SRGB_BLOCK: return encodeColors(t, false, out);
    case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
    case VK_FORMAT_BC1_RGBA_SRGB_BLOCK: return encodeColors(t, true, out);
    case VK_FORMAT_BC2_UNORM_BLOCK:
    case VK_FORMAT_BC2_SRGB_BLOCK: {
        std::memset(out, 0, 8);
        Bits to(out);
        for (const Color& c : t) to.put(uint32_t(std::lround(c[3] / 17)), 4);
        return encodeColors(t, false, out + 8);
    }
    case VK_FORMAT_BC3_UNORM_BLOCK:
    case VK_FORMAT_BC3_SRGB_BLOCK: numbers(3, false, out); return encodeColors(t, false, out + 8);
    case VK_FORMAT_BC4_UNORM_BLOCK:
    case VK_FORMAT_BC4_SNORM_BLOCK: return numbers(0, format == VK_FORMAT_BC4_SNORM_BLOCK, out);
    case VK_FORMAT_BC5_UNORM_BLOCK:
    case VK_FORMAT_BC5_SNORM_BLOCK:
        numbers(0, format == VK_FORMAT_BC5_SNORM_BLOCK, out);
        return numbers(1, format == VK_FORMAT_BC5_SNORM_BLOCK, out + 8);
    default: break;
    }
    bool clear = false;
    for (const Color& c : t) clear = clear || c[3] < 255;
    float best = 1e30f;
    for (uint32_t mode = 0; mode < 8; mode++) {
        const Mode7& m = kModes7[mode];
        if (clear && !m.alphaBits) continue;
        for (uint32_t which = 0; which < (m.subsets > 1 ? 16u : m.rotationBits ? 4u : 1u); which++) {
            uint8_t block[16];
            const float error = encode7(t, mode, m.subsets > 1 ? which : 0, m.subsets > 1 ? 0 : which, block);
            if (error < best) best = error, std::memcpy(out, block, 16);
        }
    }
}

}  // namespace test
