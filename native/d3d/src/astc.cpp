// Written from the description of the format in the Khronos Data Format Specification.
//
// A block has colours at the two ends of one or two lines, and for a grid of points how far along the
// line each lies. How finely both are counted is up to the encoder: for every kind of block there are
// a few ways that turn out best most of the time, and the one with the smallest error is taken.
#include "astc.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#if defined(__aarch64__) || defined(__arm64ec__)
#include <arm_neon.h>
#define GD_NEON 1
#endif

#pragma float_control(precise, off)

namespace gd {
namespace {

constexpr uint32_t MOST = 36;            // texels in a block
constexpr uint32_t ROOM = MOST + 12;     // places for them, so that whole vectors can be read and written

// Four texels at a time.
using F4 = float __attribute__((vector_size(16)));
using I4 = int32_t __attribute__((vector_size(16)));

F4 at(const float* p) {
    F4 v;
    memcpy(&v, p, 16);
    return v;
}
void put(float* p, F4 v) { memcpy(p, &v, 16); }
float total(F4 v) { return v[0] + v[1] + v[2] + v[3]; }
F4 most(F4 a, F4 b) { return a > b ? a : b; }
F4 least(F4 a, F4 b) { return a < b ? a : b; }
F4 fraction(F4 v) { return least(most(v, F4{}), F4{1, 1, 1, 1}); }

// ================ How numbers are counted ================

// Numbers up to [levels], as a digit of base 3 or 5 and some bits.
struct Count {
    uint16_t levels;
    uint8_t trits, quints, bits;
};
constexpr Count WEIGHTS[12] = {{2, 0, 0, 1}, {3, 1, 0, 0}, {4, 0, 0, 2}, {5, 0, 1, 0}, {6, 1, 0, 1}, {8, 0, 0, 3},
                               {10, 0, 1, 1}, {12, 1, 0, 2}, {16, 0, 0, 4}, {20, 0, 1, 2}, {24, 1, 0, 3}, {32, 0, 0, 5}};
constexpr Count COLORS[17] = {{6, 1, 0, 1}, {8, 0, 0, 3}, {10, 0, 1, 1}, {12, 1, 0, 2}, {16, 0, 0, 4}, {20, 0, 1, 2}, {24, 1, 0, 3},
                              {32, 0, 0, 5}, {40, 0, 1, 3}, {48, 1, 0, 4}, {64, 0, 0, 6}, {80, 0, 1, 4}, {96, 1, 0, 5}, {128, 0, 0, 7},
                              {160, 0, 1, 5}, {192, 1, 0, 6}, {256, 0, 0, 8}};

constexpr uint32_t bitsOf(const Count& c, uint32_t count) {
    return count * c.bits + (c.trits ? (8 * count + 4) / 5 : 0) + (c.quints ? (7 * count + 2) / 3 : 0);
}

uint32_t repeat(uint32_t value, uint32_t bits, uint32_t wanted) {
    uint32_t out = 0;
    int left = int(wanted);
    while (left > 0) {
        left -= int(bits);
        out |= left >= 0 ? value << left : value >> -left;
    }
    return out & ((1u << wanted) - 1);
}

// What a colour's code stands for, 0 to 255.
uint32_t colorOf(const Count& c, uint32_t code) {
    if (!c.trits && !c.quints) return repeat(code, c.bits, 8);
    uint32_t bits = code & ((1u << c.bits) - 1), digit = code >> c.bits, a = bits & 1 ? 0x1FF : 0, b = 0, factor = 0;
    auto bit = [&](int i) { return bits >> i & 1; };
    if (c.trits) {
        constexpr uint32_t factors[] = {0, 204, 93, 44, 22, 11, 5};
        factor = factors[c.bits];
        switch (c.bits) {
        case 2: b = bit(1) * 0b100010110; break;
        case 3: b = bit(2) << 8 | bit(1) << 7 | bit(2) << 3 | bit(1) << 2 | bit(2) << 1 | bit(1); break;
        case 4: b = bits >> 1 << 6 | bits >> 1; break;
        case 5: b = bits >> 1 << 5 | bits >> 3; break;
        case 6: b = bits >> 1 << 4 | bits >> 5; break;
        default: break;
        }
    } else {
        constexpr uint32_t factors[] = {0, 113, 54, 26, 13, 6};
        factor = factors[c.bits];
        switch (c.bits) {
        case 2: b = bit(1) * 0b100001100; break;
        case 3: b = bits >> 1 << 7 | bits >> 1 << 1 | bits >> 2; break;
        case 4: b = bits >> 1 << 6 | bits >> 2; break;
        case 5: b = bits >> 1 << 5 | bits >> 4; break;
        default: break;
        }
    }
    uint32_t t = (digit * factor + b) ^ a;
    return (a & 0x80) | (t >> 2);
}

// What a weight's code stands for, 0 to 64.
uint32_t weightOf(const Count& c, uint32_t code) {
    uint32_t value;
    if (!c.trits && !c.quints) {
        value = repeat(code, c.bits, 6);
    } else if (!c.bits) {
        constexpr uint32_t three[] = {0, 32, 63}, five[] = {0, 16, 32, 47, 63};
        value = c.trits ? three[code] : five[code];
    } else {
        uint32_t bits = code & ((1u << c.bits) - 1), digit = code >> c.bits, a = bits & 1 ? 0x7F : 0, b = 0, factor;
        if (c.trits) {
            factor = c.bits == 1 ? 50 : c.bits == 2 ? 23 : 11;
            if (c.bits == 2) b = (bits >> 1) * 0b1000101;
            if (c.bits == 3) b = bits >> 1 << 5 | bits >> 1;
        } else {
            factor = c.bits == 1 ? 28 : 13;
            if (c.bits == 2) b = (bits >> 1) * 0b1000010;
        }
        uint32_t t = (digit * factor + b) ^ a;
        value = (a & 0x20) | (t >> 2);
    }
    return value > 32 ? value + 1 : value;
}

// ================ Tables ================

struct Tables {
    // Weights by size, not by code, so that turning a line round is easy.
    uint8_t weightCode[12][32], weightValue[12][32];
    uint8_t nearestWeight[12][65], nearestValue[12][65];
    uint8_t colorCode[17][256], colorValue[17][256];  // for every colour the nearest there is
    uint8_t trits[243], quints[125];
    int16_t modes[13][13][12][2];  // by width, height, count of weights, and whether there are two of each

    // Which of two lines each texel is on, by block, as bits.
    struct Parts {
        uint32_t count;
        uint64_t mask[1024];
        uint16_t seed[1024];
    } parts[3];  // blocks of 4, 5 and 6

    Tables();
};

uint32_t hashed(uint32_t p) {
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
    return p;
}

// Which of two lines the texel at x, y is on.
bool second(uint32_t seed, uint32_t x, uint32_t y, bool small) {
    if (small) x <<= 1, y <<= 1;
    seed += 1024;
    uint32_t r = hashed(seed);
    auto part = [&](int shift) {
        uint32_t v = r >> shift & 15;
        return v * v;
    };
    uint32_t one = seed & 1 ? (seed & 2 ? 4 : 5) : 5, two = seed & 1 ? 5 : (seed & 2 ? 4 : 5);
    uint32_t a = (part(0) >> one) * x + (part(4) >> two) * y + (r >> 14), b = (part(8) >> one) * x + (part(12) >> two) * y + (r >> 10);
    return (a & 63) < (b & 63);
}

Tables::Tables() {
    for (int q = 0; q < 12; q++) {
        uint32_t levels = WEIGHTS[q].levels;
        for (uint32_t i = 0; i < levels; i++) weightCode[q][i] = uint8_t(i);
        std::sort(weightCode[q], weightCode[q] + levels, [&](uint8_t a, uint8_t b) { return weightOf(WEIGHTS[q], a) < weightOf(WEIGHTS[q], b); });
        for (uint32_t i = 0; i < levels; i++) weightValue[q][i] = uint8_t(weightOf(WEIGHTS[q], weightCode[q][i]));
        for (int v = 0; v <= 64; v++) {
            uint32_t best = 0;
            for (uint32_t i = 1; i < levels; i++)
                if (std::abs(weightValue[q][i] - v) < std::abs(weightValue[q][best] - v)) best = i;
            nearestWeight[q][v] = uint8_t(best);
            nearestValue[q][v] = weightValue[q][best];
        }
    }
    for (int q = 0; q < 17; q++)
        for (int v = 0; v < 256; v++) {
            uint32_t best = 0;
            int least = 999;
            for (uint32_t code = 0; code < COLORS[q].levels; code++) {
                int off = std::abs(int(colorOf(COLORS[q], code)) - v);
                if (off < least) least = off, best = code;
            }
            colorCode[q][v] = uint8_t(best);
            colorValue[q][v] = uint8_t(colorOf(COLORS[q], best));
        }
    // Five digits of base 3 in eight bits, three of base 5 in seven, the way the chip takes them apart.
    for (int t = 255; t >= 0; t--) {
        auto bit = [&](int i) { return t >> i & 1; };
        int c, d[5];
        if ((t >> 2 & 7) == 7) {
            c = (t >> 5 & 7) << 2 | (t & 3);
            d[4] = d[3] = 2;
        } else {
            c = t & 31;
            if ((t >> 5 & 3) == 3) d[4] = 2, d[3] = bit(7);
            else d[4] = bit(7), d[3] = t >> 5 & 3;
        }
        if ((c & 3) == 3) d[2] = 2, d[1] = c >> 4 & 1, d[0] = (c >> 3 & 1) << 1 | ((c >> 2 & 1) & ~(c >> 3 & 1));
        else if ((c >> 2 & 3) == 3) d[2] = 2, d[1] = 2, d[0] = c & 3;
        else d[2] = c >> 4 & 1, d[1] = c >> 2 & 3, d[0] = (c >> 1 & 1) << 1 | ((c & 1) & ~(c >> 1 & 1));
        trits[d[0] + 3 * d[1] + 9 * d[2] + 27 * d[3] + 81 * d[4]] = uint8_t(t);
    }
    for (int t = 127; t >= 0; t--) {
        auto bit = [&](int i) { return t >> i & 1; };
        int c, d[3];
        if ((t >> 1 & 3) == 3 && !(t >> 5 & 3)) {
            d[2] = bit(0) << 2 | (bit(4) & ~bit(0)) << 1 | (bit(3) & ~bit(0));
            d[1] = d[0] = 4;
        } else {
            if ((t >> 1 & 3) == 3) d[2] = 4, c = (t >> 3 & 3) << 3 | (~(t >> 5) & 3) << 1 | bit(0);
            else d[2] = t >> 5 & 3, c = t & 31;
            if ((c & 7) == 5) d[1] = 4, d[0] = c >> 3 & 3;
            else d[1] = c >> 3 & 3, d[0] = c & 7;
        }
        if (d[0] > 4) continue;
        quints[d[0] + 5 * d[1] + 25 * d[2]] = uint8_t(t);
    }
    memset(modes, -1, sizeof modes);
    for (int mode = 2047; mode >= 0; mode--) {
        int a = mode >> 5 & 3, b, r, w, h;
        bool two = mode >> 10 & 1, high = mode >> 9 & 1;
        if (mode & 3) {
            r = (mode >> 4 & 1) | (mode & 3) << 1;
            b = mode >> 7 & 3;
            switch (mode >> 2 & 3) {
            case 0: w = b + 4, h = a + 2; break;
            case 1: w = b + 8, h = a + 2; break;
            case 2: w = a + 2, h = b + 8; break;
            default:
                if (b & 2) w = (b & 1) + 2, h = a + 2;
                else w = a + 2, h = (b & 1) + 6;
            }
        } else {
            r = (mode >> 4 & 1) | (mode >> 2 & 3) << 1;
            b = mode >> 9 & 3;
            switch (mode >> 7 & 3) {
            case 0: w = 12, h = a + 2; break;
            case 1: w = a + 2, h = 12; break;
            case 2: w = a + 6, h = b + 6, two = high = false; break;
            default:
                if (a > 1) continue;
                w = a ? 10 : 6, h = a ? 6 : 10;
            }
        }
        if (r < 2 || w > 12 || h > 12) continue;
        modes[w][h][r - 2 + (high ? 6 : 0)][two] = int16_t(mode);
    }
    for (uint32_t block = 4; block <= 6; block++) {
        Parts& p = parts[block - 4];
        p.count = 0;
        uint32_t texels = block * block;
        uint64_t all = (1ull << texels) - 1;
        for (uint32_t seed = 0; seed < 1024; seed++) {
            uint64_t mask = 0;
            for (uint32_t i = 0; i < texels; i++) mask |= uint64_t(second(seed, i % block, i / block, texels < 31)) << i;
            // Not those that leave a line empty, nor the same once more.
            uint32_t on = uint32_t(std::popcount(mask));
            if (on < 2 || on > texels - 2) continue;
            bool known = false;
            for (uint32_t i = 0; i < p.count && !known; i++) known = p.mask[i] == mask || p.mask[i] == (~mask & all);
            if (known) continue;
            p.mask[p.count] = mask;
            p.seed[p.count++] = uint16_t(seed);
        }
    }
}

const Tables& tables() {
    static const Tables* all = new Tables;
    return *all;
}

// ================ Ways to lay out a block ================

struct Way {
    uint8_t width, height, quant;  // of the weights; quant is a place in WEIGHTS
    bool two;                      // one of the numbers of a colour has weights of its own
};

struct Layout {
    Way way;
    int mode;
    uint32_t color;    // a place in COLORS
    uint32_t points;   // of the grid
    uint32_t block;
    // Every texel's weight is made of up to four points, in sixteenths.
    uint8_t at[4][ROOM], share[4][ROOM];
    bool whole;  // a point for every texel
    // The other way round: the points that come closest to what the texels wish for, first for the rows, [down]
    // by point and texel, and then within them, [across] by texel and point.
    float down[6][6], across[6][8];
};

// How points along one side of a block are to be set for texels to come out as close as can be.
void inverse(uint32_t block, uint32_t points, float (&out)[6][6]) {
    float shares[6][6] = {}, a[6][12] = {};
    const uint32_t scale = (1024 + block / 2) / (block - 1);
    for (uint32_t x = 0; x < block; x++) {
        const uint32_t s = (scale * x * (points - 1) + 32) >> 6;
        shares[x][s >> 4] += float(16 - (s & 15)) / 16;
        if (s & 15) shares[x][(s >> 4) + 1] += float(s & 15) / 16;
    }
    for (uint32_t i = 0; i < points; i++) {
        for (uint32_t k = 0; k < points; k++)
            for (uint32_t x = 0; x < block; x++) a[i][k] += shares[x][i] * shares[x][k];
        // Far outside of what weights can be nothing is won.
        a[i][i] += 0.02f;
        for (uint32_t x = 0; x < block; x++) a[i][6 + x] = shares[x][i];
    }
    for (uint32_t i = 0; i < points; i++) {
        const float by = 1 / a[i][i];
        for (float& v : a[i]) v *= by;
        for (uint32_t k = 0; k < points; k++) {
            if (k == i) continue;
            const float times = a[k][i];
            for (uint32_t n = 0; n < 12; n++) a[k][n] -= times * a[i][n];
        }
    }
    for (uint32_t i = 0; i < points; i++) {
        // What is even stays so.
        float sum = 0;
        for (uint32_t x = 0; x < block; x++) sum += a[i][6 + x];
        for (uint32_t x = 0; x < block; x++) out[i][x] = a[i][6 + x] / sum;
    }
}

constexpr uint32_t NONE = ~0u;

uint32_t weightBits(const Way& w) { return bitsOf(WEIGHTS[w.quant], w.width * w.height * (w.two ? 2u : 1u)); }

struct Plan {
    Layout layouts[4];
    uint32_t count = 0;
};
struct Plans {
    // By block, by whether there is opacity, by the number of lines less one.
    Plan plans[3][2][2];

    static Layout make(uint32_t block, bool opacity, uint32_t lines, Way way) {
        Layout l = {};
        l.way = way;
        l.block = block;
        l.mode = tables().modes[way.width][way.height][way.quant][way.two];
        l.points = uint32_t(way.width) * way.height;
        l.whole = way.width == block && way.height == block;
        uint32_t left = 128 - 11 - 2 - (lines == 1 ? 4 : 16) - (way.two ? 2 : 0) - weightBits(way), numbers = (opacity ? 8 : 6) * lines;
        l.color = NONE;
        for (uint32_t i = 0; i < 17; i++)
            if (bitsOf(COLORS[i], numbers) <= left) l.color = i;
        uint32_t scale = (1024 + block / 2) / (block - 1);
        for (uint32_t i = 0; i < block * block; i++) {
            uint32_t s = (scale * (i % block) * (way.width - 1u) + 32) >> 6, t = (scale * (i / block) * (way.height - 1u) + 32) >> 6;
            uint32_t first = (s >> 4) + (t >> 4) * way.width, fs = s & 15, ft = t & 15, both = (fs * ft + 8) >> 4;
            const uint32_t at[4] = {first, first + 1, first + way.width, first + way.width + 1}, share[4] = {16 - fs - ft + both, fs - both, ft - both, both};
            for (int k = 0; k < 4; k++) {
                l.share[k][i] = uint8_t(share[k]);
                l.at[k][i] = uint8_t(share[k] ? at[k] : first);
            }
        }
        inverse(block, way.height, l.down);
        float within[6][6] = {};
        inverse(block, way.width, within);
        for (uint32_t x = 0; x < block; x++)
            for (uint32_t p = 0; p < way.width; p++) l.across[x][p] = within[p][x];
        return l;
    }

    Plans() {
        // Counts of weights by their place: 2, 3, 4, 5, 6, 8, 10, 12, 16, 20, 24, 32.
        auto put = [&](uint32_t block, bool opacity, uint32_t lines, std::initializer_list<Way> ways) {
            Plan& p = plans[block - 4][opacity][lines - 1];
            for (auto& w : ways) {
                Layout l = make(block, opacity, lines, w);
                if (l.mode >= 0 && l.color != NONE) p.layouts[p.count++] = l;
            }
        };
        put(6, false, 1, {{6, 6, 2, false}, {5, 5, 5, false}, {4, 4, 8, false}, {4, 4, 2, true}});
        put(6, true, 1, {{6, 6, 1, false}, {5, 5, 3, false}, {4, 4, 7, false}, {4, 4, 2, true}});
        put(6, false, 2, {{6, 6, 0, false}, {5, 5, 1, false}, {4, 4, 4, false}});
        put(6, true, 2, {{6, 6, 0, false}, {4, 4, 1, false}});
        put(5, false, 1, {{5, 5, 5, false}, {4, 4, 8, false}, {4, 4, 2, true}});
        put(5, true, 1, {{5, 5, 2, false}, {5, 5, 4, false}, {4, 4, 2, true}});
        put(5, false, 2, {{5, 5, 2, false}, {5, 5, 1, false}});
        put(5, true, 2, {{5, 5, 0, false}, {4, 4, 1, false}});
        put(4, false, 1, {{4, 4, 8, false}, {4, 4, 11, false}, {4, 4, 2, true}});
        put(4, true, 1, {{4, 4, 5, false}, {4, 4, 7, false}, {4, 4, 2, true}});
        put(4, false, 2, {{4, 4, 5, false}, {4, 4, 3, false}});
        put(4, true, 2, {{4, 4, 2, false}, {4, 4, 1, false}});
    }
};
const Plans& plans() {
    static const Plans* all = new Plans;
    return *all;
}

// ================ One block ================

struct Texels {
    alignas(16) float c[4][ROOM];  // the last one again behind the last
    uint32_t count, lanes;         // and in how many vectors they are
    bool opacity;
};

// One where a texel is on a line, for each line, and zero elsewhere and behind the last.
struct Sides {
    alignas(16) float in[2][ROOM];

    explicit Sides(uint32_t count) {
        for (uint32_t i = 0; i < ROOM; i++) in[0][i] = i < count ? 1.f : 0.f;
    }
    void split(uint64_t mask, uint32_t count) {
        for (uint32_t i = 0; i < count; i++) in[1][i] = float(mask >> i & 1), in[0][i] = 1 - in[1][i];
        for (uint32_t i = count; i < ROOM; i++) in[0][i] = in[1][i] = 0;
    }
};

struct Line {
    float from[4], to[4];
    float left[4];  // of each number, squared, what lies beside the line
};

// The line through colours that lies closest to them, with its ends at the outermost. Only the numbers of
// a colour whose bits are in [which] are looked at.
Line fit(const Texels& x, const float* in, uint32_t which) {
    F4 many = {}, sums[4] = {}, off[4][ROOM / 4];
    for (uint32_t l = 0; l < x.lanes; l++) {
        const F4 on = at(in + l * 4);
        many += on;
        for (uint32_t k = 0; k < 4; k++) sums[k] += at(x.c[k] + l * 4) * on;
    }
    const float count = std::max(total(many), 1.f);
    float mean[4];
    for (uint32_t k = 0; k < 4; k++) mean[k] = total(sums[k]) / count;
    for (uint32_t k = 0; k < 4; k++)
        for (uint32_t l = 0; l < x.lanes; l++) off[k][l] = (at(x.c[k] + l * 4) - mean[k]) * at(in + l * 4);
    F4 spread[4] = {};
    for (uint32_t a = 0; a < 4; a++)
        for (uint32_t b = a; b < 4; b++) {
            if (!(which >> a & which >> b & 1)) continue;
            F4 sum = {};
            for (uint32_t l = 0; l < x.lanes; l++) sum += off[a][l] * off[b][l];
            spread[a][b] = spread[b][a] = total(sum);
        }
    // Its direction is the one the spread turns every other into.
    uint32_t widest = 0;
    for (uint32_t a = 1; a < 4; a++)
        if (spread[a][a] > spread[widest][widest]) widest = a;
    F4 way = spread[widest];
    auto turned = [&] { return spread[0] * way[0] + spread[1] * way[1] + spread[2] * way[2] + spread[3] * way[3]; };
    for (int turn = 0; turn < 6; turn++) {
        const F4 next = turned();
        const F4 positive = most(next, -next);
        const float size = std::max(std::max(positive[0], positive[1]), std::max(positive[2], positive[3]));
        if (size < 1e-6f) break;
        way = next * (1 / size);
    }
    const float length = total(way * way);
    Line l;
    if (length < 1e-9f) {
        for (int k = 0; k < 4; k++) l.from[k] = l.to[k] = mean[k], l.left[k] = 0;
        return l;
    }
    const F4 next = turned();
    const float along = total(next * way) / length;
    for (uint32_t k = 0; k < 4; k++) l.left[k] = spread[k][k] + way[k] * (way[k] * along - 2 * next[k]) / length;
    constexpr F4 far = {1e9f, 1e9f, 1e9f, 1e9f};
    F4 low = far, high = -far;
    for (uint32_t i = 0; i < x.lanes; i++) {
        const F4 t = off[0][i] * way[0] + off[1][i] * way[1] + off[2][i] * way[2] + off[3][i] * way[3], on = at(in + i * 4);
        low = least(low, on > 0.5f ? t : far);
        high = most(high, on > 0.5f ? t : -far);
    }
    float first = std::min(std::min(low[0], low[1]), std::min(low[2], low[3])) / length, last = std::max(std::max(high[0], high[1]), std::max(high[2], high[3])) / length;
    // The chip takes the darker end first.
    if (way[0] + way[1] + way[2] < 0) std::swap(first, last);
    for (int k = 0; k < 4; k++) {
        l.from[k] = std::clamp(mean[k] + way[k] * first, 0.f, 255.f);
        l.to[k] = std::clamp(mean[k] + way[k] * last, 0.f, 255.f);
    }
    return l;
}

struct Tried {
    float error = 1e30f;
    const Layout* layout = nullptr;
    uint32_t lines = 1, seed = 0;
    bool opacity = false;
    uint32_t alone = 4;        // the number with weights of its own, if there is one
    uint8_t weights[2][MOST];  // by size
    uint8_t colors[16];        // codes
};

// The weights the texels wish for, as far as the grid and its steps can give them.
void settle(const Tables& t, const Layout& l, const Texels& x, const float* wish, uint8_t* weights, float* got) {
    alignas(16) float points[ROOM];
    if (l.whole) {
        memcpy(points, wish, x.count * sizeof(float));
    } else {
        const uint32_t block = l.block, wide = l.way.width;
        for (uint32_t p = 0; p < l.way.height; p++) {
            F4 a = {}, b = {};
            for (uint32_t y = 0; y < block; y++) {
                a += at(wish + y * block) * l.down[p][y];
                b += at(wish + y * block + 4) * l.down[p][y];
            }
            F4 c = {}, d = {};
            for (uint32_t i = 0; i < block; i++) {
                const float v = i < 4 ? a[i] : b[i - 4];
                c += at(l.across[i]) * v;
                d += at(l.across[i] + 4) * v;
            }
            put(points + p * wide, c);
            put(points + p * wide + 4, d);
        }
    }
    alignas(16) int32_t steps[ROOM];
    for (uint32_t p = 0; p < l.points; p += 4) {
        const I4 v = __builtin_convertvector(fraction(at(points + p)) * 64.f + 0.5f, I4);
        memcpy(steps + p, &v, 16);
    }
    uint8_t values[ROOM] = {}, mixed[ROOM];
    for (uint32_t p = 0; p < l.points; p++) {
        weights[p] = t.nearestWeight[l.way.quant][steps[p]];
        values[p] = t.nearestValue[l.way.quant][steps[p]];
    }
    const uint8_t* are = values;
    if (!l.whole) {
        are = mixed;
#ifdef GD_NEON
        const uint8x16x2_t table = {{vld1q_u8(values), vld1q_u8(values + 16)}};
        for (uint32_t i = 0; i < x.count; i += 16) {
            uint16x8_t low = vdupq_n_u16(8), high = low;
            for (int k = 0; k < 4; k++) {
                const uint8x16_t v = vqtbl2q_u8(table, vld1q_u8(l.at[k] + i)), s = vld1q_u8(l.share[k] + i);
                low = vmlal_u8(low, vget_low_u8(v), vget_low_u8(s));
                high = vmlal_high_u8(high, v, s);
            }
            vst1q_u8(mixed + i, vshrn_high_n_u16(vshrn_n_u16(low, 4), high, 4));
        }
#else
        for (uint32_t i = 0; i < x.count; i++) {
            uint32_t sum = 8;
            for (int k = 0; k < 4; k++) sum += uint32_t(values[l.at[k][i]]) * l.share[k][i];
            mixed[i] = uint8_t(sum >> 4);
        }
#endif
    }
    for (uint32_t i = 0; i < x.count; i++) got[i] = float(are[i]) * (1 / 64.f);
    for (uint32_t i = x.count; i < x.lanes * 4; i++) got[i] = 0;
}

// [alone] is the number that gets weights of its own, and is not on the line; 4 for none.
void attempt(const Tables& t, const Texels& x, const Layout& l, const Line* lines, uint32_t count, uint32_t alone, const Sides& sides, uint32_t seed, Tried& best) {
    const uint32_t numbers = x.opacity ? 4 : 3, planes = l.way.two ? 2 : 1;
    Tried now;
    now.layout = &l;
    now.lines = count;
    now.seed = seed;
    now.opacity = x.opacity;
    now.alone = alone;

    alignas(16) float wish[ROOM], got[2][ROOM];
    F4 along[ROOM / 4] = {};
    for (uint32_t n = 0; n < count; n++) {
        float way[4], length = 0;
        for (uint32_t k = 0; k < numbers; k++) {
            way[k] = k == alone ? 0 : lines[n].to[k] - lines[n].from[k];
            length += way[k] * way[k];
        }
        const float scale = length > 1e-6f ? 1 / length : 0;
        for (uint32_t i = 0; i < x.lanes; i++) {
            F4 v = {};
            for (uint32_t k = 0; k < numbers; k++) v += (at(x.c[k] + i * 4) - lines[n].from[k]) * way[k];
            along[i] += fraction(v * scale) * at(sides.in[n] + i * 4);
        }
    }
    for (uint32_t i = 0; i < x.lanes; i++) put(wish + i * 4, along[i]);
    settle(t, l, x, wish, now.weights[0], got[0]);
    if (l.way.two) {
        const float* c = x.c[alone];
        F4 low = at(c), high = low;
        for (uint32_t i = 1; i < x.lanes; i++) low = least(low, at(c + i * 4)), high = most(high, at(c + i * 4));
        const float first = std::min(std::min(low[0], low[1]), std::min(low[2], low[3])), last = std::max(std::max(high[0], high[1]), std::max(high[2], high[3]));
        const float scale = last > first ? 1 / (last - first) : 0;
        for (uint32_t i = 0; i < x.lanes; i++) put(wish + i * 4, (at(c + i * 4) - first) * scale);
        settle(t, l, x, wish, now.weights[1], got[1]);
    }

    // The ends that suit the weights there now are, and what the chip makes of it all.
    now.error = 0;
    auto& value = t.colorValue[l.color];
    for (uint32_t n = 0; n < count && now.error < best.error; n++) {
        F4 aa[2] = {}, ab[2] = {}, bb[2] = {}, ax[4] = {}, bx[4] = {};
        for (uint32_t i = 0; i < x.lanes; i++) {
            const F4 in = at(sides.in[n] + i * 4);
            F4 a[2], b[2];
            for (uint32_t p = 0; p < planes; p++) {
                b[p] = at(got[p] + i * 4) * in;
                a[p] = in - b[p];
                aa[p] += a[p] * a[p];
                ab[p] += a[p] * b[p];
                bb[p] += b[p] * b[p];
            }
            for (uint32_t k = 0; k < numbers; k++) {
                const uint32_t p = k == alone;
                ax[k] += a[p] * at(x.c[k] + i * 4);
                bx[k] += b[p] * at(x.c[k] + i * 4);
            }
        }
        int ends[2][4];
        for (uint32_t k = 0; k < numbers; k++) {
            const uint32_t p = k == alone;
            const float a = total(aa[p]), m = total(ab[p]), b = total(bb[p]), u = total(ax[k]), v = total(bx[k]), whole = a * b - m * m;
            float from, to;
            if (whole > 1e-3f) {
                from = (u * b - v * m) / whole;
                to = (v * a - u * m) / whole;
            } else {
                from = to = a + b > 0 ? (u + v) / (a + 2 * m + b) : 0;
            }
            ends[0][k] = int(std::clamp(from + 0.5f, 0.f, 255.f));
            ends[1][k] = int(std::clamp(to + 0.5f, 0.f, 255.f));
        }
        const int sums[2] = {value[ends[0][0]] + value[ends[0][1]] + value[ends[0][2]], value[ends[1][0]] + value[ends[1][1]] + value[ends[1][2]]};
        // The other way round would mean another colour to the chip. This happens to nearly even ones.
        if (sums[1] < sums[0]) {
            for (uint32_t k = 0; k < 3; k++) ends[0][k] = ends[1][k] = (ends[0][k] + ends[1][k] + 1) / 2;
        }
        uint8_t* codes = now.colors + n * numbers * 2;
        F4 error = {};
        for (uint32_t k = 0; k < numbers; k++) {
            codes[k * 2] = t.colorCode[l.color][ends[0][k]];
            codes[k * 2 + 1] = t.colorCode[l.color][ends[1][k]];
            const float a = value[ends[0][k]], b = float(value[ends[1][k]]) - a;
            const float* w = got[k == alone];
            for (uint32_t i = 0; i < x.lanes; i++) {
                const F4 off = (at(w + i * 4) * b + a - at(x.c[k] + i * 4)) * at(sides.in[n] + i * 4);
                error += off * off;
            }
        }
        now.error += total(error);
    }
    if (now.error < best.error) best = now;
}

// ================ Writing it down ================

struct Bits {
    uint64_t word[2] = {};
    void put(uint32_t at, uint32_t value, uint32_t count) {
        const uint64_t v = value & ((1ull << count) - 1);
        word[at >> 6] |= v << (at & 63);
        if ((at & 63) + count > 64) word[1] |= v >> (64 - at);
    }
};

// A row of numbers, digits and bits mixed. [turned] writes it from the last bit of the block backwards.
void write(Bits& bits, uint32_t at, const Count& c, const uint8_t* codes, uint32_t count, bool turned) {
    const Tables& t = tables();
    const uint32_t end = bitsOf(c, count), mask = (1u << c.bits) - 1;
    Bits row;
    uint32_t to = 0;
    auto put = [&](uint32_t value, uint32_t n) {
        // What is not there of the last digits is all zeros.
        n = std::min(n, end - to);
        row.put(to, value, n);
        to += n;
    };
    if (c.trits) {
        for (uint32_t i = 0; i < count; i += 5) {
            uint32_t v[5] = {}, powers[5] = {1, 3, 9, 27, 81}, all = 0;
            for (uint32_t k = 0; k < 5 && i + k < count; k++) v[k] = codes[i + k], all += (v[k] >> c.bits) * powers[k];
            uint32_t digits = t.trits[all];
            constexpr uint32_t from[5] = {0, 2, 4, 5, 7}, bitsAfter[5] = {2, 2, 1, 2, 1};
            for (uint32_t k = 0; k < 5; k++) {
                put(v[k] & mask, c.bits);
                put(digits >> from[k], bitsAfter[k]);
            }
        }
    } else if (c.quints) {
        for (uint32_t i = 0; i < count; i += 3) {
            uint32_t v[3] = {}, powers[3] = {1, 5, 25}, all = 0;
            for (uint32_t k = 0; k < 3 && i + k < count; k++) v[k] = codes[i + k], all += (v[k] >> c.bits) * powers[k];
            uint32_t digits = t.quints[all];
            constexpr uint32_t from[3] = {0, 3, 5}, bitsAfter[3] = {3, 2, 2};
            for (uint32_t k = 0; k < 3; k++) {
                put(v[k] & mask, c.bits);
                put(digits >> from[k], bitsAfter[k]);
            }
        }
    } else {
        for (uint32_t i = 0; i < count; i++) put(codes[i], c.bits);
    }
    if (turned) {
        bits.word[1] |= __builtin_bitreverse64(row.word[0]);
        bits.word[0] |= __builtin_bitreverse64(row.word[1]);
    } else {
        bits.word[0] |= row.word[0] << at;
        bits.word[1] |= row.word[1] << at | row.word[0] >> (64 - at);
    }
}

void store(const Tried& b, uint8_t* out) {
    const Layout& l = *b.layout;
    const Tables& t = tables();
    Bits bits;
    bits.put(0, uint32_t(l.mode), 11);
    bits.put(11, b.lines - 1, 2);
    uint32_t kind = b.opacity ? 12 : 8, at = 17;
    if (b.lines == 1) {
        bits.put(13, kind, 4);
    } else {
        bits.put(13, b.seed, 10);
        bits.put(23, 0, 2);
        bits.put(25, kind, 4);
        at = 29;
    }
    write(bits, at, COLORS[l.color], b.colors, (b.opacity ? 8 : 6) * b.lines, false);
    uint8_t codes[MOST * 2];
    uint32_t planes = l.way.two ? 2 : 1;
    for (uint32_t p = 0; p < l.points; p++)
        for (uint32_t k = 0; k < planes; k++) codes[p * planes + k] = t.weightCode[l.way.quant][b.weights[k][p]];
    write(bits, 0, WEIGHTS[l.way.quant], codes, l.points * planes, true);
    if (l.way.two) bits.put(128 - weightBits(l.way) - 2, b.alone, 2);
    memcpy(out, bits.word, 16);
}

// The same colour everywhere.
void storeEven(const uint8_t* color, uint8_t* out) {
    Bits bits;
    bits.word[0] = 0xFFFFFFFFFFFFFDFCull;
    for (int k = 0; k < 4; k++) bits.word[1] |= uint64_t(color[k] * 257u) << (k * 16);
    memcpy(out, bits.word, 16);
}

// Splits the texels in two by colour, and finds the two patterns of the format that come closest.
void split(const Tables& t, const Texels& x, const Sides& whole, uint32_t block, uint32_t (&out)[2]) {
    // From the two that lie farthest apart, moved to the middle of their own a few times.
    alignas(16) float apart[ROOM];
    auto farthest = [&](const float* c) {
        for (uint32_t l = 0; l < x.lanes; l++) {
            F4 sum = {};
            for (int k = 0; k < 4; k++) sum += (at(x.c[k] + l * 4) - c[k]) * (at(x.c[k] + l * 4) - c[k]);
            put(apart + l * 4, sum);
        }
        return uint32_t(std::max_element(apart, apart + x.count) - apart);
    };
    float one[4] = {x.c[0][0], x.c[1][0], x.c[2][0], x.c[3][0]}, two[4], all[4];
    const uint32_t a = farthest(one);
    for (int k = 0; k < 4; k++) one[k] = x.c[k][a];
    const uint32_t b = farthest(one);
    for (int k = 0; k < 4; k++) {
        two[k] = x.c[k][b];
        F4 sum = {};
        for (uint32_t l = 0; l < x.lanes; l++) sum += at(x.c[k] + l * 4) * at(whole.in[0] + l * 4);
        all[k] = total(sum);
    }
    uint64_t mask = 0;
    for (int turn = 0; turn < 4; turn++) {
        const uint64_t before = mask;
        F4 sums[4] = {}, many = {};
        mask = 0;
        for (uint32_t l = 0; l < x.lanes; l++) {
            F4 first = {}, second = {}, c[4];
            for (int k = 0; k < 4; k++) {
                c[k] = at(x.c[k] + l * 4);
                first += (c[k] - one[k]) * (c[k] - one[k]);
                second += (c[k] - two[k]) * (c[k] - two[k]);
            }
            const I4 nearer = second < first, bits = nearer & I4{1, 2, 4, 8};
            mask |= uint64_t(uint32_t(bits[0] + bits[1] + bits[2] + bits[3])) << (l * 4);
            const F4 on = (nearer ? F4{1, 1, 1, 1} : F4{}) * at(whole.in[0] + l * 4);
            many += on;
            for (int k = 0; k < 4; k++) sums[k] += c[k] * on;
        }
        mask &= (1ull << x.count) - 1;
        if (mask == before) break;
        const float there = total(many), here = float(x.count) - there;
        for (int k = 0; k < 4; k++) {
            const float sum = total(sums[k]);
            if (here > 0) one[k] = (all[k] - sum) / here;
            if (there > 0) two[k] = sum / there;
        }
    }
    auto& parts = t.parts[block - 4];
    alignas(16) uint8_t off[1024 + 16];
    uint32_t i = 0;
#ifdef GD_NEON
    const uint64x2_t wanted = vdupq_n_u64(mask);
    const uint8x8_t count = vdup_n_u8(uint8_t(x.count));
    for (; i < parts.count; i += 8) {
        uint8x16_t n[4];
        for (int k = 0; k < 4; k++) n[k] = vcntq_u8(vreinterpretq_u8_u64(veorq_u64(vld1q_u64(parts.mask + i + k * 2), wanted)));
        const uint8x16_t sum = vpaddq_u8(vpaddq_u8(n[0], n[1]), vpaddq_u8(n[2], n[3]));
        const uint8x8_t is = vget_low_u8(vpaddq_u8(sum, sum));
        vst1_u8(off + i, vmin_u8(is, vsub_u8(count, is)));
    }
#else
    for (; i < parts.count; i++) {
        const uint32_t is = uint32_t(std::popcount(parts.mask[i] ^ mask));
        off[i] = uint8_t(std::min(is, x.count - is));
    }
#endif
    for (uint32_t& found : out) {
        uint8_t closest = 255;
        for (uint32_t k = 0; k < parts.count; k++) closest = std::min(closest, off[k]);
        found = uint32_t(static_cast<const uint8_t*>(memchr(off, closest, parts.count)) - off);
        off[found] = 255;
    }
}

float encodeBlock(const uint8_t (&texels)[MOST][4], uint32_t block, uint8_t* out) {
    Texels x;
    x.count = block * block;
    x.lanes = (x.count + 3) / 4;
    uint32_t first, differs = 0, together = ~0u;
    memcpy(&first, texels[0], 4);
    for (uint32_t i = 0; i < x.count; i++) {
        uint32_t word;
        memcpy(&word, texels[i], 4);
        differs |= word ^ first;
        together &= word;
    }
    if (!differs) {
        if (out) storeEven(texels[0], out);
        return 0;
    }
    x.opacity = together >> 24 != 255;
    for (uint32_t i = 0; i < x.lanes * 4; i++)
        for (int k = 0; k < 4; k++) x.c[k][i] = texels[std::min(i, x.count - 1)][k];
    const Tables& t = tables();
    auto& all = plans().plans[block - 4][x.opacity];
    const uint32_t which = x.opacity ? 15 : 7;
    // Below this nobody sees what another way would better.
    const float enough = float(x.count) * 2;
    Tried best;
    Sides sides(x.count);
    Line lines[2] = {fit(x, sides.in[0], which)};
    for (uint32_t i = 0; i < all[0].count && best.error > enough; i++) {
        auto& l = all[0].layouts[i];
        if (!l.way.two) {
            attempt(t, x, l, lines, 1, 4, sides, 0, best);
            continue;
        }
        // The number that is off the line the most goes its own way, and must not bend that of the others.
        const float* left = lines[0].left;
        const uint32_t alone = uint32_t(std::max_element(left, left + 4) - left);
        if (left[alone] < enough / 2) continue;
        const Line others = fit(x, sides.in[0], which & ~(1u << alone));
        attempt(t, x, l, &others, 1, alone, sides, 0, best);
    }
    // Two lines only where one is seen to fail, for it takes as long again.
    if (best.error > float(x.count) * 12) {
        uint32_t parts[2];
        split(t, x, sides, block, parts);
        for (uint32_t part : parts) {
            sides.split(t.parts[block - 4].mask[part], x.count);
            for (uint32_t n = 0; n < 2; n++) lines[n] = fit(x, sides.in[n], which);
            for (uint32_t i = 0; i < all[1].count; i++) attempt(t, x, all[1].layouts[i], lines, 2, 4, sides, t.parts[block - 4].seed[part], best);
        }
    }
    if (out) store(best, out);
    return best.error;
}

void gather(const uint8_t* texels, uint32_t rowPitch, uint32_t width, uint32_t height, uint32_t block, uint32_t bx, uint32_t by, uint8_t (&to)[MOST][4]) {
    for (uint32_t y = 0; y < block; y++) {
        const uint8_t* row = texels + size_t(std::min(by * block + y, height - 1)) * rowPitch;
        for (uint32_t x = 0; x < block; x++) memcpy(to[y * block + x], row + size_t(std::min(bx * block + x, width - 1)) * 4, 4);
    }
}

}  // namespace

uint64_t encodeAstc(const uint8_t* texels, uint32_t rowPitch, uint32_t width, uint32_t height, uint32_t block, uint8_t* out, float* worst) {
    uint32_t columns = (width + block - 1) / block, rows = (height + block - 1) / block;
    double error = 0;
    uint8_t from[MOST][4];
    for (uint32_t y = 0; y < rows; y++)
        for (uint32_t x = 0; x < columns; x++, out += 16) {
            gather(texels, rowPitch, width, height, block, x, y, from);
            float one = encodeBlock(from, block, out);
            error += double(one);
            if (worst) *worst = std::max(*worst, one / float(block * block * 4));
        }
    return uint64_t(error);
}

double tryAstc(const uint8_t* texels, uint32_t rowPitch, uint32_t width, uint32_t height, uint32_t block, uint32_t step, float* worst) {
    uint32_t columns = (width + block - 1) / block, rows = (height + block - 1) / block, tried = 0;
    double error = 0;
    uint8_t from[MOST][4];
    for (uint32_t i = step / 2; i < columns * rows; i += step, tried++) {
        gather(texels, rowPitch, width, height, block, i % columns, i / columns, from);
        float one = encodeBlock(from, block, nullptr);
        error += double(one);
        if (worst) *worst = std::max(*worst, one / float(block * block * 4));
    }
    return tried ? error / tried / (block * block * 4) : 0;
}

}  // namespace gd
