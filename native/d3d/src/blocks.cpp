#include "blocks.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace gd {
namespace {

// Which line each texel is on, two bits of them where there are three.
constexpr uint16_t TWO[64] = {
    0xcccc, 0x8888, 0xeeee, 0xecc8, 0xc880, 0xfeec, 0xfec8, 0xec80,
    0xc800, 0xffec, 0xfe80, 0xe800, 0xffe8, 0xff00, 0xfff0, 0xf000,
    0xf710, 0x008e, 0x7100, 0x08ce, 0x008c, 0x7310, 0x3100, 0x8cce,
    0x088c, 0x3110, 0x6666, 0x366c, 0x17e8, 0x0ff0, 0x718e, 0x399c,
    0xaaaa, 0xf0f0, 0x5a5a, 0x33cc, 0x3c3c, 0x55aa, 0x9696, 0xa55a,
    0x73ce, 0x13c8, 0x324c, 0x3bdc, 0x6996, 0xc33c, 0x9966, 0x0660,
    0x0272, 0x04e4, 0x4e40, 0x2720, 0xc936, 0x936c, 0x39c6, 0x639c,
    0x9336, 0x9cc6, 0x817e, 0xe718, 0xccf0, 0x0fcc, 0x7744, 0xee22};
constexpr uint32_t THREE[64] = {
    0xaa685050, 0x6a5a5040, 0x5a5a4200, 0x5450a0a8, 0xa5a50000, 0xa0a05050, 0x5555a0a0, 0x5a5a5050,
    0xaa550000, 0xaa555500, 0xaaaa5500, 0x90909090, 0x94949494, 0xa4a4a4a4, 0xa9a59450, 0x2a0a4250,
    0xa5945040, 0x0a425054, 0xa5a5a500, 0x55a0a0a0, 0xa8a85454, 0x6a6a4040, 0xa4a45000, 0x1a1a0500,
    0x0050a4a4, 0xaaa59090, 0x14696914, 0x69691400, 0xa08585a0, 0xaa821414, 0x50a4a450, 0x6a5a0200,
    0xa9a58000, 0x5090a0a8, 0xa8a09050, 0x24242424, 0x00aa5500, 0x24924924, 0x24499224, 0x50a50a50,
    0x500aa550, 0xaaaa4444, 0x66660000, 0xa5a0a5a0, 0x50a050a0, 0x69286928, 0x44aaaa44, 0x66666600,
    0xaa444444, 0x54a854a8, 0x95809580, 0x96969600, 0xa85454a8, 0x80959580, 0xaa141414, 0x96960000,
    0xaaaa1414, 0xa05050a0, 0xa0a5a5a0, 0x96000000, 0x40804080, 0xa9a8a9a8, 0xaaaaaa44, 0x2a4a5254};

// The texel whose place is stored with one bit less, of every line but the first.
constexpr uint8_t SECOND[64] = {
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
    15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6,
    6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15};
constexpr uint8_t SECOND_OF_THREE[64] = {
    3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3,
    3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
    8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15,
    3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3};
constexpr uint8_t THIRD[64] = {
    15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8,
    15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
    15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8,
    15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8};

constexpr uint8_t WEIGHTS[3][16] = {{0, 21, 43, 64}, {0, 9, 18, 27, 37, 46, 55, 64}, {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64}};

// How the eight kinds of blocks spend their bits.
struct Kind {
    uint8_t lines, shape, rotation, selection, color, alpha, ownLast, sharedLast, place, secondPlace;
};
constexpr Kind KINDS[8] = {
    {3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0}, {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},
    {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2}, {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0}};

struct Bits {
    uint64_t low, high;
    uint32_t take(uint32_t count) {
        const uint32_t v = uint32_t(low) & ((1u << count) - 1);
        if (count) {
            low = low >> count | high << (64 - count);
            high >>= count;
        }
        return v;
    }
};

void bc7(const uint8_t* block, uint8_t (&out)[16][4]) {
    Bits bits;
    memcpy(&bits, block, 16);
    if (!block[0]) {
        memset(out, 0, sizeof out);
        return;
    }
    const uint32_t mode = uint32_t(std::countr_zero(block[0]));
    const Kind& k = KINDS[mode];
    bits.take(mode + 1);
    const uint32_t shape = bits.take(k.shape), rotation = bits.take(k.rotation), selection = bits.take(k.selection), ends = k.lines * 2u;
    uint32_t e[6][4], last[6] = {};
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t i = 0; i < ends; i++) e[i][c] = bits.take(c < 3 ? k.color : k.alpha);
    if (k.ownLast)
        for (uint32_t i = 0; i < ends; i++) last[i] = bits.take(1);
    if (k.sharedLast)
        for (uint32_t i = 0; i < ends; i += 2) last[i] = last[i + 1] = bits.take(1);
    const uint32_t more = k.ownLast | k.sharedLast;
    for (uint32_t i = 0; i < ends; i++)
        for (uint32_t c = 0; c < 4; c++) {
            uint32_t n = c < 3 ? k.color : k.alpha;
            if (!n) {
                e[i][c] = 255;
                continue;
            }
            uint32_t v = more ? e[i][c] << 1 | last[i] : e[i][c];
            n += more;
            v <<= 8 - n;
            e[i][c] = v | v >> n;
        }
    uint8_t place[16], other[16] = {};
    const uint32_t anchor = k.lines == 2 ? SECOND[shape] : k.lines == 3 ? SECOND_OF_THREE[shape] : 0, anchor2 = k.lines == 3 ? THIRD[shape] : 0;
    for (uint32_t t = 0; t < 16; t++) place[t] = uint8_t(bits.take(k.place - (!t || t == anchor || t == anchor2)));
    if (k.secondPlace)
        for (uint32_t t = 0; t < 16; t++) other[t] = uint8_t(bits.take(k.secondPlace - !t));
    const uint8_t *first = WEIGHTS[k.place - 2], *second = k.secondPlace ? WEIGHTS[k.secondPlace - 2] : first;
    for (uint32_t t = 0; t < 16; t++) {
        const uint32_t line = k.lines == 1 ? 0 : k.lines == 2 ? TWO[shape] >> t & 1 : THREE[shape] >> (2 * t) & 3;
        const uint32_t one = first[place[t]], two = k.secondPlace ? second[other[t]] : one;
        const uint32_t color = selection ? two : one, alpha = selection ? one : two;
        const uint32_t *a = e[line * 2], *b = e[line * 2 + 1];
        for (uint32_t c = 0; c < 4; c++) {
            const uint32_t w = c < 3 ? color : alpha;
            out[t][c] = uint8_t((a[c] * (64 - w) + b[c] * w + 32) >> 6);
        }
        if (rotation) std::swap(out[t][rotation - 1], out[t][3]);
    }
}

void colors(const uint8_t* block, uint8_t (&out)[16][4]) {
    uint16_t ends[2];
    uint32_t places;
    memcpy(ends, block, 4);
    memcpy(&places, block + 4, 4);
    uint32_t c[4][3];
    for (int i = 0; i < 2; i++) {
        const uint32_t r = ends[i] >> 11, g = ends[i] >> 5 & 63, b = ends[i] & 31;
        c[i][0] = r << 3 | r >> 2;
        c[i][1] = g << 2 | g >> 4;
        c[i][2] = b << 3 | b >> 2;
    }
    for (int k = 0; k < 3; k++) {
        c[2][k] = (2 * c[0][k] + c[1][k] + 1) / 3;
        c[3][k] = (c[0][k] + 2 * c[1][k] + 1) / 3;
    }
    for (uint32_t t = 0; t < 16; t++)
        for (int k = 0; k < 3; k++) out[t][k] = uint8_t(c[places >> (2 * t) & 3][k]);
}

void bc2(const uint8_t* block, uint8_t (&out)[16][4]) {
    colors(block + 8, out);
    for (uint32_t t = 0; t < 16; t++) out[t][3] = uint8_t((block[t / 2] >> (t % 2 * 4) & 15) * 17);
}

void bc3(const uint8_t* block, uint8_t (&out)[16][4]) {
    colors(block + 8, out);
    uint64_t places = 0;
    memcpy(&places, block + 2, 6);
    const uint32_t a = block[0], b = block[1];
    uint32_t v[8] = {a, b, 0, 0, 0, 0, 0, 255};
    for (uint32_t i = 2; i < (a > b ? 8u : 6u); i++) v[i] = a > b ? ((8 - i) * a + (i - 1) * b + 3) / 7 : ((6 - i) * a + (i - 1) * b + 2) / 5;
    for (uint32_t t = 0; t < 16; t++) out[t][3] = uint8_t(v[places >> (3 * t) & 7]);
}

}  // namespace

void plainOf(Blocks kind, const uint8_t* blocks, uint32_t width, uint32_t rows, uint8_t* texels, uint32_t rowPitch) {
    uint8_t one[16][4];
    for (uint32_t x = 0; x < width; x += 4, blocks += 16) {
        kind == Blocks::Bc7 ? bc7(blocks, one) : kind == Blocks::Bc3 ? bc3(blocks, one) : bc2(blocks, one);
        const uint32_t wide = std::min(4u, width - x);
        for (uint32_t y = 0; y < rows; y++) memcpy(texels + size_t(y) * rowPitch + size_t(x) * 4, one[y * 4], size_t(wide) * 4);
    }
}

}  // namespace gd
