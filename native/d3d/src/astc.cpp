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

#pragma float_control(precise, off)

namespace gd {
namespace {

constexpr uint32_t MOST = 36;  // texels in a block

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
    uint8_t nearestWeight[12][65];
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
    bool two;                      // opacity has weights of its own
};

struct Layout {
    Way way;
    int mode;
    uint32_t color;    // a place in COLORS
    uint32_t points;   // of the grid
    // Every texel's weight is made of up to four points, in sixteenths.
    uint8_t at[MOST][4], share[MOST][4];
    float total[MOST];  // of every point's shares
    bool whole;         // a point for every texel
};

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
                l.share[i][k] = uint8_t(share[k]);
                l.at[i][k] = uint8_t(share[k] ? at[k] : first);
                l.total[l.at[i][k]] += float(share[k]);
            }
        }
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
        put(6, false, 1, {{6, 6, 2, false}, {5, 5, 5, false}, {4, 4, 8, false}});
        put(6, true, 1, {{6, 6, 1, false}, {5, 5, 3, false}, {4, 4, 7, false}, {4, 4, 2, true}});
        put(6, false, 2, {{6, 6, 0, false}, {5, 5, 1, false}, {4, 4, 4, false}});
        put(6, true, 2, {{6, 6, 0, false}, {4, 4, 1, false}});
        put(5, false, 1, {{5, 5, 5, false}, {4, 4, 8, false}});
        put(5, true, 1, {{5, 5, 2, false}, {5, 5, 4, false}, {4, 4, 2, true}});
        put(5, false, 2, {{5, 5, 2, false}, {5, 5, 1, false}});
        put(5, true, 2, {{5, 5, 0, false}, {4, 4, 1, false}});
        put(4, false, 1, {{4, 4, 8, false}, {4, 4, 11, false}});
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
    float c[4][MOST];
    uint32_t count;
    bool opacity;
};

struct Line {
    float from[4], to[4];
};

// The line through colours that lies closest to them, with its ends at the outermost.
Line fit(const Texels& x, const uint8_t* on, uint32_t which, uint32_t numbers) {
    float mean[4] = {}, count = 0;
    float chosen[MOST];
    for (uint32_t i = 0; i < x.count; i++) {
        chosen[i] = on[i] == which ? 1.f : 0.f;
        count += chosen[i];
    }
    if (count == 0) count = 1;
    for (uint32_t k = 0; k < 4; k++) {
        float sum = 0;
        for (uint32_t i = 0; i < x.count; i++) sum += x.c[k][i] * chosen[i];
        mean[k] = sum / count;
    }
    float spread[4][4] = {};
    for (uint32_t a = 0; a < numbers; a++)
        for (uint32_t b = a; b < numbers; b++) {
            float sum = 0;
            for (uint32_t i = 0; i < x.count; i++) sum += (x.c[a][i] - mean[a]) * (x.c[b][i] - mean[b]) * chosen[i];
            spread[a][b] = spread[b][a] = sum;
        }
    // Its direction is the one the spread turns every other into.
    uint32_t most = 0;
    for (uint32_t a = 1; a < numbers; a++)
        if (spread[a][a] > spread[most][most]) most = a;
    float way[4] = {};
    for (uint32_t a = 0; a < numbers; a++) way[a] = spread[most][a];
    for (int turn = 0; turn < 6; turn++) {
        float next[4] = {}, size = 0;
        for (uint32_t a = 0; a < numbers; a++)
            for (uint32_t b = 0; b < numbers; b++) next[a] += spread[a][b] * way[b];
        for (float n : next) size = std::max(size, std::fabs(n));
        if (size < 1e-6f) break;
        for (uint32_t a = 0; a < 4; a++) way[a] = next[a] / size;
    }
    float length = way[0] * way[0] + way[1] * way[1] + way[2] * way[2] + way[3] * way[3];
    Line l;
    if (length < 1e-9f) {
        for (int k = 0; k < 4; k++) l.from[k] = l.to[k] = mean[k];
        return l;
    }
    float least = 1e9f, largest = -1e9f;
    for (uint32_t i = 0; i < x.count; i++) {
        float t = ((x.c[0][i] - mean[0]) * way[0] + (x.c[1][i] - mean[1]) * way[1] + (x.c[2][i] - mean[2]) * way[2] + (x.c[3][i] - mean[3]) * way[3]) / length;
        if (chosen[i] == 0.f) continue;
        least = std::min(least, t);
        largest = std::max(largest, t);
    }
    // The chip takes the darker end first.
    if (way[0] + way[1] + way[2] < 0) std::swap(least, largest);
    for (int k = 0; k < 4; k++) {
        l.from[k] = std::clamp(mean[k] + way[k] * least, 0.f, 255.f);
        l.to[k] = std::clamp(mean[k] + way[k] * largest, 0.f, 255.f);
    }
    return l;
}

struct Tried {
    float error = 1e30f;
    const Layout* layout = nullptr;
    uint32_t lines = 1, seed = 0;
    bool opacity = false;
    uint8_t weights[2][MOST];  // by size
    uint8_t colors[16];        // codes
};

// The weights the texels wish for, as far as the grid and its steps can give them.
void settle(const Layout& l, uint32_t count, const float* wish, uint8_t* weights, float* got) {
    const Tables& t = tables();
    float points[MOST];
    if (l.whole) {
        memcpy(points, wish, count * sizeof(float));
    } else {
        for (uint32_t p = 0; p < l.points; p++) points[p] = 0;
        for (uint32_t i = 0; i < count; i++)
            for (int k = 0; k < 4; k++) points[l.at[i][k]] += wish[i] * float(l.share[i][k]);
        for (uint32_t p = 0; p < l.points; p++) points[p] /= l.total[p];
        // The mean of what is around is too even: what is missing is put on top.
        for (int turn = 0; turn < 2; turn++) {
            float more[MOST] = {};
            for (uint32_t i = 0; i < count; i++) {
                float is = 0;
                for (int k = 0; k < 4; k++) is += points[l.at[i][k]] * float(l.share[i][k]);
                float off = wish[i] - is * (1 / 16.f);
                for (int k = 0; k < 4; k++) more[l.at[i][k]] += off * float(l.share[i][k]);
            }
            for (uint32_t p = 0; p < l.points; p++) points[p] = std::clamp(points[p] + 1.4f * more[p] / l.total[p], 0.f, 1.f);
        }
    }
    uint32_t values[MOST];
    for (uint32_t p = 0; p < l.points; p++) {
        weights[p] = t.nearestWeight[l.way.quant][uint32_t(std::clamp(points[p], 0.f, 1.f) * 64.f + 0.5f)];
        values[p] = t.weightValue[l.way.quant][weights[p]];
    }
    if (l.whole) {
        for (uint32_t i = 0; i < count; i++) got[i] = float(values[i]) * (1 / 64.f);
    } else {
        for (uint32_t i = 0; i < count; i++) {
            uint32_t sum = 8;
            for (int k = 0; k < 4; k++) sum += values[l.at[i][k]] * l.share[i][k];
            got[i] = float(sum >> 4) * (1 / 64.f);
        }
    }
}

void attempt(const Texels& x, const Layout& l, const Line* lines, uint32_t count, const uint8_t* on, uint32_t seed, Tried& best) {
    const Tables& t = tables();
    const uint32_t numbers = x.opacity ? 4 : 3, together = l.way.two ? 3 : numbers;
    Tried now;
    now.layout = &l;
    now.lines = count;
    now.seed = seed;
    now.opacity = x.opacity;

    float wish[MOST], alone[MOST], got[2][MOST];
    float start[2][4], way[2][4], scale[2], alphaScale = 0;
    for (uint32_t n = 0; n < count; n++) {
        float length = 0;
        for (uint32_t k = 0; k < 4; k++) {
            start[n][k] = lines[n].from[k];
            way[n][k] = k < together ? lines[n].to[k] - lines[n].from[k] : 0;
            length += way[n][k] * way[n][k];
        }
        scale[n] = length > 1e-6f ? 1 / length : 0;
    }
    for (uint32_t i = 0; i < x.count; i++) {
        uint32_t n = on[i];
        float along = (x.c[0][i] - start[n][0]) * way[n][0] + (x.c[1][i] - start[n][1]) * way[n][1] + (x.c[2][i] - start[n][2]) * way[n][2] +
                      (x.c[3][i] - start[n][3]) * way[n][3];
        wish[i] = std::clamp(along * scale[n], 0.f, 1.f);
    }
    settle(l, x.count, wish, now.weights[0], got[0]);
    float low = 255, high = 0;
    if (l.way.two) {
        for (uint32_t i = 0; i < x.count; i++) low = std::min(low, x.c[3][i]), high = std::max(high, x.c[3][i]);
        alphaScale = high > low ? 1 / (high - low) : 0;
        for (uint32_t i = 0; i < x.count; i++) alone[i] = (x.c[3][i] - low) * alphaScale;
        settle(l, x.count, alone, now.weights[1], got[1]);
    }

    // The ends that suit the weights there now are, and what the chip makes of it all.
    now.error = 0;
    for (uint32_t n = 0; n < count; n++) {
        uint8_t* codes = now.colors + n * numbers * 2;
        int ends[2][4];
        for (uint32_t k = 0; k < numbers; k++) {
            const float* w = got[k == 3 && l.way.two];
            float aa = 0, ab = 0, bb = 0, ax = 0, bx = 0;
            for (uint32_t i = 0; i < x.count; i++) {
                float in = on[i] == n ? 1.f : 0.f, b = w[i] * in, a = in - b;
                aa += a * a;
                ab += a * b;
                bb += b * b;
                ax += a * x.c[k][i];
                bx += b * x.c[k][i];
            }
            float whole = aa * bb - ab * ab, from, to;
            if (whole > 1e-3f) {
                from = (ax * bb - bx * ab) / whole;
                to = (bx * aa - ax * ab) / whole;
            } else {
                from = to = aa + bb > 0 ? (ax + bx) / (aa + 2 * ab + bb) : 0;
            }
            ends[0][k] = int(std::clamp(from + 0.5f, 0.f, 255.f));
            ends[1][k] = int(std::clamp(to + 0.5f, 0.f, 255.f));
        }
        auto& value = t.colorValue[l.color];
        int sums[2] = {value[ends[0][0]] + value[ends[0][1]] + value[ends[0][2]], value[ends[1][0]] + value[ends[1][1]] + value[ends[1][2]]};
        // The other way round would mean another colour to the chip. This happens to nearly even ones.
        if (sums[1] < sums[0]) {
            for (uint32_t k = 0; k < 3; k++) ends[0][k] = ends[1][k] = (ends[0][k] + ends[1][k] + 1) / 2;
        }
        for (uint32_t k = 0; k < numbers; k++) {
            codes[k * 2] = t.colorCode[l.color][ends[0][k]];
            codes[k * 2 + 1] = t.colorCode[l.color][ends[1][k]];
            float a = value[ends[0][k]], b = float(value[ends[1][k]]) - a;
            const float* w = got[k == 3 && l.way.two];
            float sum = 0;
            for (uint32_t i = 0; i < x.count; i++) {
                float off = (a + b * w[i] - x.c[k][i]) * (on[i] == n ? 1.f : 0.f);
                sum += off * off;
            }
            now.error += sum;
        }
    }
    if (now.error < best.error) best = now;
}

// ================ Writing it down ================

struct Bits {
    uint64_t word[2] = {};
    void put(uint32_t at, uint32_t value, uint32_t count) {
        for (uint32_t i = 0; i < count; i++) word[(at + i) >> 6] |= uint64_t(value >> i & 1) << ((at + i) & 63);
    }
};

// A row of numbers, digits and bits mixed. [turned] writes it from the last bit of the block backwards.
void write(Bits& bits, uint32_t at, const Count& c, const uint8_t* codes, uint32_t count, bool turned) {
    const Tables& t = tables();
    uint32_t end = at + bitsOf(c, count);
    auto put = [&](uint32_t value, uint32_t n) {
        for (uint32_t i = 0; i < n && at < end; i++, at++) bits.put(turned ? 127 - at : at, value >> i & 1, 1);
    };
    uint32_t mask = (1u << c.bits) - 1;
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
    if (l.way.two) bits.put(128 - weightBits(l.way) - 2, 3, 2);
    memcpy(out, bits.word, 16);
}

// The same colour everywhere.
void storeEven(const uint8_t* color, uint8_t* out) {
    Bits bits;
    bits.word[0] = 0xFFFFFFFFFFFFFDFCull;
    for (int k = 0; k < 4; k++) bits.word[1] |= uint64_t(color[k] * 257u) << (k * 16);
    memcpy(out, bits.word, 16);
}

// Splits the texels in two by colour, and finds the pattern of the format that comes closest.
uint32_t split(const Texels& x, uint32_t block, uint8_t* on, uint32_t skip) {
    // From the two that lie farthest apart, moved to the middle of their own a few times.
    uint32_t a = 0, b = 0;
    auto apart = [&](const float* c, uint32_t i) {
        float sum = 0;
        for (int k = 0; k < 4; k++) sum += (x.c[k][i] - c[k]) * (x.c[k][i] - c[k]);
        return sum;
    };
    float one[4] = {x.c[0][0], x.c[1][0], x.c[2][0], x.c[3][0]}, far = -1;
    for (uint32_t i = 0; i < x.count; i++)
        if (float d = apart(one, i); d > far) far = d, a = i;
    for (int k = 0; k < 4; k++) one[k] = x.c[k][a];
    far = -1;
    for (uint32_t i = 0; i < x.count; i++)
        if (float d = apart(one, i); d > far) far = d, b = i;
    float two[4] = {x.c[0][b], x.c[1][b], x.c[2][b], x.c[3][b]};
    uint64_t mask = 0;
    for (int turn = 0; turn < 4; turn++) {
        uint64_t before = mask;
        float sums[2][4] = {}, counts[2] = {};
        mask = 0;
        for (uint32_t i = 0; i < x.count; i++) {
            bool second = apart(two, i) < apart(one, i);
            mask |= uint64_t(second) << i;
            counts[second]++;
            for (int k = 0; k < 4; k++) sums[second][k] += x.c[k][i];
        }
        if (mask == before) break;
        for (int k = 0; k < 4; k++) {
            if (counts[0] > 0) one[k] = sums[0][k] / counts[0];
            if (counts[1] > 0) two[k] = sums[1][k] / counts[1];
        }
    }
    auto& parts = tables().parts[block - 4];
    uint32_t best = 0, least = ~0u;
    for (uint32_t i = 0; i < parts.count; i++) {
        if (i == skip) continue;
        uint32_t off = uint32_t(std::popcount(parts.mask[i] ^ mask));
        off = std::min(off, x.count - off);
        if (off < least) least = off, best = i;
    }
    for (uint32_t i = 0; i < x.count; i++) on[i] = uint8_t(parts.mask[best] >> i & 1);
    return best;
}

float encodeBlock(const uint8_t (&texels)[MOST][4], uint32_t block, uint8_t* out) {
    Texels x;
    x.count = block * block;
    uint32_t first, differs = 0;
    memcpy(&first, texels[0], 4);
    x.opacity = false;
    for (uint32_t i = 0; i < x.count; i++) {
        uint32_t word;
        memcpy(&word, texels[i], 4);
        differs |= word ^ first;
        x.opacity |= texels[i][3] != 255;
        for (int k = 0; k < 4; k++) x.c[k][i] = texels[i][k];
    }
    if (!differs) {
        if (out) storeEven(texels[0], out);
        return 0;
    }
    auto& all = plans().plans[block - 4][x.opacity];
    const uint32_t numbers = x.opacity ? 4 : 3;
    Tried best;
    uint8_t on[MOST] = {};
    Line lines[2] = {fit(x, on, 0, numbers)};
    // With weights of its own opacity must not bend the line of the colours.
    Line colors = x.opacity ? fit(x, on, 0, 3) : lines[0];
    for (uint32_t i = 0; i < all[0].count; i++) {
        auto& l = all[0].layouts[i];
        attempt(x, l, l.way.two ? &colors : lines, 1, on, 0, best);
    }
    // Two lines only where one is seen to fail, for it takes as long again.
    if (best.error > float(x.count) * 12) {
        uint32_t skip = NONE;
        for (int turn = 0; turn < 2; turn++) {
            uint32_t part = split(x, block, on, skip);
            skip = part;
            for (uint32_t n = 0; n < 2; n++) lines[n] = fit(x, on, n, numbers);
            for (uint32_t i = 0; i < all[1].count; i++) attempt(x, all[1].layouts[i], lines, 2, on, tables().parts[block - 4].seed[part], best);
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
