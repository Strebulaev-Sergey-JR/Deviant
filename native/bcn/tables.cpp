// The numbers that turning BC blocks into ASTC and EAC ones takes and that depend on no texture. Written
// from the descriptions of the formats in the Khronos Data Format Specification.
#include "layer.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "places.h"

namespace bcn {
namespace {

// Numbers up to [levels], as a digit of base 3 or 5 above some bits.
struct Count {
    uint32_t levels, digits, bits;
};
// in the order of places.h
constexpr Count kColors[] = {{16, 0, 4}, {24, 3, 3}, {32, 0, 5}, {40, 5, 3}, {48, 3, 4},
                             {96, 3, 5}, {160, 5, 5}, {192, 3, 6}, {256, 0, 8}};
constexpr Count kWeights[] = {{4, 0, 2}, {5, 5, 0}, {6, 3, 1}, {8, 0, 3}, {12, 3, 2}, {16, 0, 4}};

uint32_t repeat(uint32_t value, uint32_t bits, uint32_t wanted) {
    uint32_t out = 0;
    for (int left = int(wanted); left > 0;) {
        left -= int(bits);
        out |= left >= 0 ? value << left : value >> -left;
    }
    return out;
}

// What the code of a colour stands for, 0 to 255.
uint32_t colorOf(const Count& c, uint32_t code) {
    if (!c.digits) return repeat(code, c.bits, 8);
    // Only from three bits up, which is all that is used here.
    const uint32_t bits = code & ((1u << c.bits) - 1), high = bits >> 1, a = bits & 1 ? 0x1ff : 0;
    uint32_t factor, b;
    if (c.digits == 3) {
        factor = c.bits == 3 ? 44 : c.bits == 4 ? 22 : c.bits == 5 ? 11 : 5;
        b = c.bits == 3 ? high << 7 | high << 2 | high : c.bits == 4 ? high << 6 | high : c.bits == 5 ? high << 5 | high >> 2 : high << 4 | high >> 4;
    } else {
        factor = c.bits == 3 ? 26 : 6;
        b = c.bits == 3 ? high << 7 | high << 1 | high >> 1 : high << 5 | high >> 3;
    }
    const uint32_t t = ((code >> c.bits) * factor + b) ^ a;
    return (a & 0x80) | t >> 2;
}

// What the code of a weight stands for, 0 to 64.
uint32_t weightOf(const Count& c, uint32_t code) {
    uint32_t value;
    if (!c.digits) {
        value = repeat(code, c.bits, 6);
    } else if (!c.bits) {
        constexpr uint32_t five[] = {0, 16, 32, 47, 63};
        value = five[code];
    } else {
        const uint32_t bits = code & ((1u << c.bits) - 1), a = bits & 1 ? 0x7f : 0;
        const uint32_t t = ((code >> c.bits) * (c.bits == 1 ? 50 : 23) + (bits >> 1) * 0x45) ^ a;
        value = (a & 0x20) | t >> 2;
    }
    return value > 32 ? value + 1 : value;
}

template <class Of>
uint32_t nearest(const Count& c, uint32_t to, Of of) {
    uint32_t best = 0;
    int least = 999;
    for (uint32_t code = 0; code < c.levels; code++) {
        const int off = std::abs(int(of(c, code)) - int(to));
        if (off < least) least = off, best = code;
    }
    return best | of(c, best) << 8;
}

// Digits as the chip takes them out of a byte or seven bits; false for what stands for none.
void digits3(uint32_t t, uint32_t (&d)[5]) {
    uint32_t c;
    if ((t >> 2 & 7) == 7) {
        c = (t >> 5) << 2 | (t & 3);
        d[4] = d[3] = 2;
    } else {
        c = t & 31;
        const bool two = (t >> 5 & 3) == 3;
        d[4] = two ? 2 : t >> 7;
        d[3] = two ? t >> 7 : t >> 5 & 3;
    }
    if ((c & 3) == 3) {
        d[2] = 2, d[1] = c >> 4, d[0] = (c >> 3 & 1) << 1 | (c >> 2 & ~(c >> 3) & 1);
    } else if ((c >> 2 & 3) == 3) {
        d[2] = 2, d[1] = 2, d[0] = c & 3;
    } else {
        d[2] = c >> 4, d[1] = c >> 2 & 3, d[0] = (c >> 1 & 1) << 1 | (c & ~(c >> 1) & 1);
    }
}

void digits5(uint32_t t, uint32_t (&d)[3]) {
    if ((t >> 1 & 3) == 3 && !(t >> 5 & 3)) {
        const uint32_t low = t & 1;
        d[2] = low << 2 | (t >> 4 & ~low & 1) << 1 | (t >> 3 & ~low & 1);
        d[1] = d[0] = 4;
        return;
    }
    uint32_t c;
    if ((t >> 1 & 3) == 3) d[2] = 4, c = (t >> 3 & 3) << 3 | (~(t >> 5) & 3) << 1 | (t & 1);
    else d[2] = t >> 5 & 3, c = t & 31;
    if ((c & 7) == 5) d[1] = 4, d[0] = c >> 3;
    else d[1] = c >> 3, d[0] = c & 7;
}

// The texels of a block of 4x4 that ASTC puts on the second of two lines for a seed.
uint32_t secondLine(uint32_t seed) {
    uint32_t p = seed + 1024;
    const uint32_t odd = p & 1, pair = p & 2;
    p ^= p >> 15;
    p -= p << 17;
    p += p << 7;
    p += p << 4;
    p ^= p >> 5;
    p += p << 16;
    p ^= p >> 7;
    p ^= p >> 3;
    p ^= p << 6;
    p ^= p >> 17;
    auto part = [&](int shift) {
        const uint32_t v = p >> shift & 15;
        return v * v;
    };
    const uint32_t one = odd && pair ? 4 : 5, two = odd || !pair ? 5 : 4;
    uint32_t mask = 0;
    for (uint32_t i = 0; i < 16; i++) {
        const uint32_t x = (i & 3) * 2, y = (i >> 2) * 2;
        const uint32_t a = (part(0) >> one) * x + (part(4) >> two) * y + (p >> 14);
        const uint32_t b = (part(8) >> one) * x + (part(12) >> two) * y + (p >> 10);
        mask |= uint32_t((a & 63) < (b & 63)) << i;
    }
    return mask;
}

constexpr uint32_t kPartitions2[64] = {
#include "partitions2.inc"
};
constexpr uint32_t kPartitions3[64] = {
#include "partitions3.inc"
};
constexpr int kEacOffsets[128] = {
#include "eac.inc"
};

}  // namespace

std::vector<uint32_t> makeTables() {
    std::vector<uint32_t> out(TABLE_WORDS);

    // From the last to the first, so that where several stand for the same digits the lowest stays, in
    // which the bits that are not written for a row that ends early are zero.
    auto byte = [&](uint32_t from, uint32_t at, uint32_t value) {
        uint32_t& word = out[from + at / 4];
        word = (word & ~(255u << at % 4 * 8)) | value << at % 4 * 8;
    };
    for (uint32_t t = 256; t--;) {
        uint32_t d[5];
        digits3(t, d);
        byte(TRITS, d[0] + 3 * d[1] + 9 * d[2] + 27 * d[3] + 81 * d[4], t);
    }
    for (uint32_t t = 128; t--;) {
        uint32_t d[3];
        digits5(t, d);
        if (d[0] <= 4) byte(QUINTS, d[0] + 5 * d[1] + 25 * d[2], t);
    }

    uint32_t* to = &out[COLORS];
    for (const Count& c : kColors)
        for (uint32_t v = 0; v < 256; v += 2) *to++ = nearest(c, v, colorOf) | nearest(c, v + 1, colorOf) << 16;
    to = &out[WEIGHTS];
    for (const Count& c : kWeights)
        for (uint32_t v = 0; v <= 64; v++) *to++ = nearest(c, v, weightOf);

    uint32_t lines[1024];
    for (uint32_t seed = 0; seed < 1024; seed++) lines[seed] = secondLine(seed);
    to = &out[SPLITS];
    auto split = [&](uint32_t wanted) {
        uint32_t best = 0;
        int least = 99;
        for (uint32_t seed = 0; seed < 1024; seed++) {
            const int off = __builtin_popcount(lines[seed] ^ wanted);
            if (std::min(off, 16 - off) < least) least = std::min(off, 16 - off), best = seed;
        }
        *to++ = best | lines[best] << 16;
    };
    for (uint32_t shape : kPartitions2) split(shape);
    for (uint32_t shape : kPartitions3)
        for (uint32_t alone = 0; alone < 3; alone++) {
            uint32_t mask = 0;
            for (uint32_t i = 0; i < 16; i++) mask |= uint32_t((shape >> 2 * i & 3) == alone) << i;
            split(mask);
        }

    // Even steps from 0 to a span, by each table and factor with the base that suits them best.
    to = &out[EVEN];
    for (int steps : {7, 5})
        for (int span = 0; span < 256; span++) {
            float best = 1e9f;
            for (uint32_t way = 0; way < 16; way++) {
                const int* offs = &kEacOffsets[8 * way];
                const float whole = float(offs[7] - offs[3]);
                for (int more = 0; more < 4; more++) {
                    const float factor = std::min(std::max(std::floor(float(span) / whole) + float(more), 1.0f), 15.0f);
                    float base = float(span) / 2 - float(offs[7] + offs[3]) / 2 * factor;
                    for (int again = 0; again < 4; again++) {
                        float error = 0, moved = 0;
                        uint32_t codes = 0;
                        for (int i = 0; i <= steps; i++) {
                            const float value = float(span * i) / float(steps);
                            float off = 1e9f;
                            uint32_t took = 0;
                            for (uint32_t k = 0; k < 8; k++) {
                                const float by = value - (base + float(offs[k]) * factor);
                                if (std::fabs(by) < std::fabs(off)) off = by, took = k;
                            }
                            error += off * off;
                            moved += off;
                            codes |= took << 3 * i;
                        }
                        if (error < best && base >= 0) {
                            best = error;
                            to[0] = way | uint32_t(factor) << 4 | uint32_t(base * 16 + 0.5f) << 8;
                            to[1] = codes;
                        }
                        base += moved / float(steps + 1);
                    }
                }
            }
            to += 2;
        }
    return out;
}

}  // namespace bcn
