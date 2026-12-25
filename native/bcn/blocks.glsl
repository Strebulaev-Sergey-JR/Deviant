// Takes BC1-BC7 blocks apart. One invocation per 4x4 block.

layout(local_size_x = 8, local_size_y = 8) in;

// VkFormat - VK_FORMAT_BC1_RGB_UNORM_BLOCK, the one without sRGB where there are both
layout(constant_id = 0) const int FORMAT = 0;

layout(set = 0, binding = 0, std430) readonly buffer Source { uint src[]; };
layout(set = 0, binding = 1, std430) writeonly buffer Target { uint dst[]; };

layout(push_constant) uniform Region {
    uint offset;       // all three in words of src
    uint rowStride;
    uint sliceStride;
    uint blocksX;
    uint blocksY;
    uint slices;
};

const bool BC1 = FORMAT < 4;
const bool BC2 = FORMAT == 4 || FORMAT == 5;
const bool BC3 = FORMAT == 6 || FORMAT == 7;
const bool BC4 = FORMAT == 8 || FORMAT == 9;
const bool BC5 = FORMAT == 10 || FORMAT == 11;
const bool BC6 = FORMAT == 12 || FORMAT == 13;
const bool SIGNED = FORMAT == 9 || FORMAT == 11 || FORMAT == 13;

uvec4 block;
uint pixels[16];    // RGBA8, or one channel byte pair for BC4 and BC5
uvec2 halves[16];   // RGBA16F

// What a BC7 block says of itself: how many colour lines it has and which texels are on which, and which
// channel has indices of its own (0 to 3), or 4.
uint subsets = 1u, shape = 0u, apart = 4u;

uint bits(uint pos, uint n) {
    if (n == 0u) return 0u;
    uint word = pos >> 5, shift = pos & 31u;
    uint v = block[word] >> shift;
    if (shift + n > 32u) v |= block[word + 1u] << (32u - shift);
    return v & ((1u << n) - 1u);
}

// --- BC1-BC5 ---

uvec3 rgb565(uint c) {
    uvec3 v = uvec3(c >> 11, (c >> 5) & 63u, c & 31u);
    return uvec3((v.r << 3) | (v.r >> 2), (v.g << 2) | (v.g >> 4), (v.b << 3) | (v.b >> 2));
}

uint rgba8(uvec3 c, uint a) { return c.r | (c.g << 8) | (c.b << 16) | (a << 24); }

// The colour half of BC1, BC2 and BC3, starting at word w of the block.
void colors(uint w) {
    uint c0 = block[w] & 0xffffu, c1 = block[w] >> 16;
    uvec3 a = rgb565(c0), b = rgb565(c1);
    uint palette[4];
    palette[0] = rgba8(a, 255u);
    palette[1] = rgba8(b, 255u);
    if (!BC1 || c0 > c1) {
        palette[2] = rgba8((2u * a + b + 1u) / 3u, 255u);
        palette[3] = rgba8((a + 2u * b + 1u) / 3u, 255u);
    } else {
        palette[2] = rgba8((a + b) / 2u, 255u);
        palette[3] = FORMAT < 2 ? 0xff000000u : 0u;  // only the RGBA variants punch through
    }
    for (uint i = 0u; i < 16u; i++) pixels[i] = palette[(block[w + 1u] >> (2u * i)) & 3u];
}

int divRound(int v, int d) { return v < 0 ? -((-v + d / 2) / d) : (v + d / 2) / d; }

// The interpolated single channel of BC3 alpha, BC4 and BC5, starting at bit pos of the block.
void channel(uint pos, bool isSigned, out uint values[16]) {
    int r0 = int(bits(pos, 8u)), r1 = int(bits(pos + 8u, 8u));
    int lo = 0, hi = 255;
    if (isSigned) {
        r0 = bitfieldExtract(r0, 0, 8);
        r1 = bitfieldExtract(r1, 0, 8);
        lo = -127;
        hi = 127;
    }
    bool eight = r0 > r1;
    r0 = max(r0, lo);
    r1 = max(r1, lo);
    int palette[8];
    palette[0] = r0;
    palette[1] = r1;
    for (int i = 2; i < 8; i++) {
        if (eight) palette[i] = divRound((8 - i) * r0 + (i - 1) * r1, 7);
        else if (i < 6) palette[i] = divRound((6 - i) * r0 + (i - 1) * r1, 5);
        else palette[i] = i == 6 ? lo : hi;
    }
    for (uint i = 0u; i < 16u; i++)
        values[i] = uint(palette[bits(pos + 16u + 3u * i, 3u)]) & 255u;
}

// --- BC6H and BC7 ---

const uint partitions2[64] = uint[](
#include "partitions2.inc"
);

const uint partitions3[64] = uint[](
#include "partitions3.inc"
);

// The texel whose index is stored with one bit less, per partition and subset.
const uint anchor2[64] = uint[](
#include "anchor2.inc"
);
const uint anchor3a[64] = uint[](
#include "anchor3a.inc"
);
const uint anchor3b[64] = uint[](
#include "anchor3b.inc"
);

const uint weights2[4] = uint[](0u, 21u, 43u, 64u);
const uint weights3[8] = uint[](0u, 9u, 18u, 27u, 37u, 46u, 55u, 64u);
const uint weights4[16] = uint[](0u, 4u, 9u, 13u, 17u, 21u, 26u, 30u, 34u, 38u, 43u, 47u, 51u, 55u, 60u, 64u);

uint weight(uint index, uint n) {
    return n == 2u ? weights2[index] : n == 3u ? weights3[index] : weights4[index];
}

// Per BC7 mode: subsets, partition bits, rotation bits, index selection bits, colour bits,
// alpha bits, endpoint p-bits, shared p-bits, index bits, secondary index bits.
const uint modes7[80] = uint[](
    3u, 4u, 0u, 0u, 4u, 0u, 1u, 0u, 3u, 0u,
    2u, 6u, 0u, 0u, 6u, 0u, 0u, 1u, 3u, 0u,
    3u, 6u, 0u, 0u, 5u, 0u, 0u, 0u, 2u, 0u,
    2u, 6u, 0u, 0u, 7u, 0u, 1u, 0u, 2u, 0u,
    1u, 0u, 2u, 1u, 5u, 6u, 0u, 0u, 2u, 3u,
    1u, 0u, 2u, 0u, 7u, 8u, 0u, 0u, 2u, 2u,
    1u, 0u, 0u, 0u, 7u, 7u, 1u, 0u, 4u, 0u,
    2u, 6u, 0u, 0u, 5u, 5u, 1u, 0u, 2u, 0u);

void bc7() {
    uint mode = uint(findLSB(block[0] & 255u));
    if ((block[0] & 255u) == 0u) {
        for (int i = 0; i < 16; i++) pixels[i] = 0u;
        return;
    }
    uint m = mode * 10u;
    uint ns = modes7[m], pb = modes7[m + 1u], rb = modes7[m + 2u], isb = modes7[m + 3u];
    uint cb = modes7[m + 4u], ab = modes7[m + 5u], epb = modes7[m + 6u], spb = modes7[m + 7u];
    uint ib = modes7[m + 8u], ib2 = modes7[m + 9u];
    uint pos = mode + 1u;
    subsets = ns;
    shape = bits(pos, pb);
    pos += pb;
    uint rotation = bits(pos, rb);
    pos += rb;
    uint selection = bits(pos, isb);
    pos += isb;
    if (ib2 != 0u) apart = (rotation + 3u) & 3u;

    uvec4 e[6];
    for (uint c = 0u; c < 4u; c++) {
        uint n = c < 3u ? cb : ab;
        for (uint i = 0u; i < 2u * ns; i++) {
            e[i][c] = bits(pos, n);
            pos += n;
        }
    }
    uint pbit[6];
    for (uint i = 0u; i < 2u * ns; i++) {
        if (epb != 0u) pbit[i] = bits(pos + i, 1u);
        else if (spb != 0u) pbit[i] = bits(pos + i / 2u, 1u);
        else pbit[i] = 0u;
    }
    pos += epb != 0u ? 2u * ns : spb != 0u ? ns : 0u;
    uint extra = epb + spb;
    for (uint i = 0u; i < 2u * ns; i++) {
        for (uint c = 0u; c < 4u; c++) {
            uint n = c < 3u ? cb : ab;
            if (n == 0u) {
                e[i][c] = 255u;
                continue;
            }
            uint v = extra != 0u ? (e[i][c] << 1) | pbit[i] : e[i][c];
            n += extra;
            v <<= 8u - n;
            e[i][c] = v | (v >> n);
        }
    }

    uint pos2 = pos + 16u * ib - ns;
    for (uint t = 0u; t < 16u; t++) {
        uint subset = 0u;
        bool anchor = t == 0u;
        if (ns == 2u) {
            subset = (partitions2[shape] >> t) & 1u;
            anchor = anchor || t == anchor2[shape];
        } else if (ns == 3u) {
            subset = (partitions3[shape] >> (2u * t)) & 3u;
            anchor = anchor || t == anchor3a[shape] || t == anchor3b[shape];
        }
        uint n = anchor ? ib - 1u : ib;
        uint index = bits(pos, n);
        pos += n;
        uint colorWeight = weight(index, ib), alphaWeight = colorWeight;
        if (ib2 != 0u) {
            uint n2 = t == 0u ? ib2 - 1u : ib2;
            uint index2 = bits(pos2, n2);
            pos2 += n2;
            if (selection != 0u) colorWeight = weight(index2, ib2);
            else alphaWeight = weight(index2, ib2);
        }
        uvec4 a = e[2u * subset], b = e[2u * subset + 1u];
        uvec4 c = (a * (64u - colorWeight) + b * colorWeight + 32u) >> 6;
        c.a = (a.a * (64u - alphaWeight) + b.a * alphaWeight + 32u) >> 6;
        if (rotation == 1u) c = c.agbr;
        else if (rotation == 2u) c = c.rabg;
        else if (rotation == 3u) c = c.rgab;
        pixels[t] = rgba8(c.rgb, c.a);
    }
}

// The endpoint fields of each BC6H mode in the order they are stored. A field is
// endpoint + 4 * channel (12: the shape), its lowest bit and its width; R fields are stored
// with the highest bit first.
#define F(field, low, count) (uint(field) | uint(low) << 4 | uint(count) << 8)
#define R(field, low, count) (F(field, low, count) | 4096u)
#define RW 0
#define RX 1
#define RY 2
#define RZ 3
#define GW 4
#define GX 5
#define GY 6
#define GZ 7
#define BW 8
#define BX 9
#define BY 10
#define BZ 11
#define D F(12, 0, 5)
#define W10 F(RW, 0, 10), F(GW, 0, 10), F(BW, 0, 10)

const uint fields6[] = uint[](
    // 0: 10.555
    F(GY,4,1), F(BY,4,1), F(BZ,4,1), W10, F(RX,0,5), F(GZ,4,1), F(GY,0,4), F(GX,0,5), F(BZ,0,1),
    F(GZ,0,4), F(BX,0,5), F(BZ,1,1), F(BY,0,4), F(RY,0,5), F(BZ,2,1), F(RZ,0,5), F(BZ,3,1), D,
    // 1: 7.666
    F(GY,5,1), F(GZ,4,1), F(GZ,5,1), F(RW,0,7), F(BZ,0,1), F(BZ,1,1), F(BY,4,1), F(GW,0,7),
    F(BY,5,1), F(BZ,2,1), F(GY,4,1), F(BW,0,7), F(BZ,3,1), F(BZ,5,1), F(BZ,4,1), F(RX,0,6),
    F(GY,0,4), F(GX,0,6), F(GZ,0,4), F(BX,0,6), F(BY,0,4), F(RY,0,6), F(RZ,0,6), D,
    // 2: 11.544
    W10, F(RX,0,5), F(RW,10,1), F(GY,0,4), F(GX,0,4), F(GW,10,1), F(BZ,0,1), F(GZ,0,4), F(BX,0,4),
    F(BW,10,1), F(BZ,1,1), F(BY,0,4), F(RY,0,5), F(BZ,2,1), F(RZ,0,5), F(BZ,3,1), D,
    // 3: 11.454
    W10, F(RX,0,4), F(RW,10,1), F(GZ,4,1), F(GY,0,4), F(GX,0,5), F(GW,10,1), F(GZ,0,4), F(BX,0,4),
    F(BW,10,1), F(BZ,1,1), F(BY,0,4), F(RY,0,4), F(BZ,0,1), F(BZ,2,1), F(RZ,0,4), F(GY,4,1),
    F(BZ,3,1), D,
    // 4: 11.445
    W10, F(RX,0,4), F(RW,10,1), F(BY,4,1), F(GY,0,4), F(GX,0,4), F(GW,10,1), F(BZ,0,1), F(GZ,0,4),
    F(BX,0,5), F(BW,10,1), F(BY,0,4), F(RY,0,4), F(BZ,1,1), F(BZ,2,1), F(RZ,0,4), F(BZ,4,1),
    F(BZ,3,1), D,
    // 5: 9.555
    F(RW,0,9), F(BY,4,1), F(GW,0,9), F(GY,4,1), F(BW,0,9), F(BZ,4,1), F(RX,0,5), F(GZ,4,1),
    F(GY,0,4), F(GX,0,5), F(BZ,0,1), F(GZ,0,4), F(BX,0,5), F(BZ,1,1), F(BY,0,4), F(RY,0,5),
    F(BZ,2,1), F(RZ,0,5), F(BZ,3,1), D,
    // 6: 8.655
    F(RW,0,8), F(GZ,4,1), F(BY,4,1), F(GW,0,8), F(BZ,2,1), F(GY,4,1), F(BW,0,8), F(BZ,3,1),
    F(BZ,4,1), F(RX,0,6), F(GY,0,4), F(GX,0,5), F(BZ,0,1), F(GZ,0,4), F(BX,0,5), F(BZ,1,1),
    F(BY,0,4), F(RY,0,6), F(RZ,0,6), D,
    // 7: 8.565
    F(RW,0,8), F(BZ,0,1), F(BY,4,1), F(GW,0,8), F(GY,5,1), F(GY,4,1), F(BW,0,8), F(GZ,5,1),
    F(BZ,4,1), F(RX,0,5), F(GZ,4,1), F(GY,0,4), F(GX,0,6), F(GZ,0,4), F(BX,0,5), F(BZ,1,1),
    F(BY,0,4), F(RY,0,5), F(BZ,2,1), F(RZ,0,5), F(BZ,3,1), D,
    // 8: 8.556
    F(RW,0,8), F(BZ,1,1), F(BY,4,1), F(GW,0,8), F(BY,5,1), F(GY,4,1), F(BW,0,8), F(BZ,5,1),
    F(BZ,4,1), F(RX,0,5), F(GZ,4,1), F(GY,0,4), F(GX,0,5), F(BZ,0,1), F(GZ,0,4), F(BX,0,6),
    F(BY,0,4), F(RY,0,5), F(BZ,2,1), F(RZ,0,5), F(BZ,3,1), D,
    // 9: 6.666
    F(RW,0,6), F(GZ,4,1), F(BZ,0,1), F(BZ,1,1), F(BY,4,1), F(GW,0,6), F(GY,5,1), F(BY,5,1),
    F(BZ,2,1), F(GY,4,1), F(BW,0,6), F(GZ,5,1), F(BZ,3,1), F(BZ,5,1), F(BZ,4,1), F(RX,0,6),
    F(GY,0,4), F(GX,0,6), F(GZ,0,4), F(BX,0,6), F(BY,0,4), F(RY,0,6), F(RZ,0,6), D,
    // 10: 10.10
    W10, F(RX,0,10), F(GX,0,10), F(BX,0,10),
    // 11: 11.9
    W10, F(RX,0,9), F(RW,10,1), F(GX,0,9), F(GW,10,1), F(BX,0,9), F(BW,10,1),
    // 12: 12.8
    W10, F(RX,0,8), R(RW,10,2), F(GX,0,8), R(GW,10,2), F(BX,0,8), R(BW,10,2),
    // 13: 16.4
    W10, F(RX,0,4), R(RW,10,6), F(GX,0,4), R(GW,10,6), F(BX,0,4), R(BW,10,6));

const uint first6[15] = uint[](0u, 20u, 44u, 63u, 84u, 105u, 125u, 145u, 167u, 189u, 213u, 219u, 228u, 237u, 246u);
const int endpointBits[14] = int[](10, 7, 11, 11, 11, 9, 8, 8, 8, 6, 10, 11, 12, 16);
const ivec3 deltaBits[14] = ivec3[](
    ivec3(5), ivec3(6), ivec3(5, 4, 4), ivec3(4, 5, 4), ivec3(4, 4, 5), ivec3(5), ivec3(6, 5, 5),
    ivec3(5, 6, 5), ivec3(5, 5, 6), ivec3(6), ivec3(10), ivec3(9), ivec3(8), ivec3(4));

ivec3 extend(ivec3 v, ivec3 n) {
    return ivec3(bitfieldExtract(v.r, 0, n.r), bitfieldExtract(v.g, 0, n.g), bitfieldExtract(v.b, 0, n.b));
}

int unquantize(int v, int n) {
    if (!SIGNED) {
        if (n >= 15 || v == 0) return v;
        if (v == (1 << n) - 1) return 0xffff;
        return ((v << 16) + 0x8000) >> n;
    }
    if (n >= 16) return v;
    int a = abs(v), u;
    if (a == 0) u = 0;
    else if (a >= (1 << (n - 1)) - 1) u = 0x7fff;
    else u = ((a << 15) + 0x4000) >> (n - 1);
    return v < 0 ? -u : u;
}

uint toHalf(int v) {
    if (!SIGNED) return uint((v * 31) >> 6);
    int a = (abs(v) * 31) >> 5;
    return uint(v < 0 && a != 0 ? a | 0x8000 : a);
}

void bc6h() {
    uint mode = block[0] & 3u, pos = 2u;
    if (mode >= 2u) {
        uint m = block[0] & 31u;
        pos = 5u;
        if (mode == 2u) mode = 2u + (m >> 2);
        else mode = (m >> 2) < 4u ? 10u + (m >> 2) : 14u;
    }
    if (mode == 14u) {  // reserved
        for (int i = 0; i < 16; i++) halves[i] = uvec2(0u, 0x3c000000u);
        return;
    }

    int e[13];
    for (int i = 0; i < 13; i++) e[i] = 0;
    for (uint i = first6[mode]; i < first6[mode + 1u]; i++) {
        uint f = fields6[i], n = (f >> 8) & 15u;
        uint v = bits(pos, n);
        if ((f & 4096u) != 0u) v = bitfieldReverse(v) >> (32u - n);
        e[f & 15u] |= int(v << ((f >> 4) & 15u));
        pos += n;
    }

    bool two = mode < 10u, transformed = mode != 9u && mode != 10u;
    int n = endpointBits[mode];
    ivec3 p[4];
    for (int i = 0; i < 4; i++) p[i] = ivec3(e[i], e[4 + i], e[8 + i]);
    if (SIGNED) p[0] = extend(p[0], ivec3(n));
    for (int i = 1; i < (two ? 4 : 2); i++) {
        if (SIGNED || transformed) p[i] = extend(p[i], deltaBits[mode]);
        if (transformed) {
            p[i] = (p[0] + p[i]) & ((1 << n) - 1);
            if (SIGNED) p[i] = extend(p[i], ivec3(n));
        }
    }
    for (int i = 0; i < (two ? 4 : 2); i++)
        p[i] = ivec3(unquantize(p[i].r, n), unquantize(p[i].g, n), unquantize(p[i].b, n));

    uint shape = uint(e[12]), ib = two ? 3u : 4u;
    for (uint t = 0u; t < 16u; t++) {
        uint subset = 0u;
        bool anchor = t == 0u;
        if (two) {
            subset = (partitions2[shape] >> t) & 1u;
            anchor = anchor || t == anchor2[shape];
        }
        uint count = anchor ? ib - 1u : ib;
        int w = int(weight(bits(pos, count), ib));
        pos += count;
        ivec3 c = (p[2u * subset] * (64 - w) + p[2u * subset + 1u] * w + 32) >> 6;
        halves[t] = uvec2(toHalf(c.r) | (toHalf(c.g) << 16), toHalf(c.b) | 0x3c000000u);
    }
}

// The block of this invocation; false past the last.
bool load() {
    uvec3 id = gl_GlobalInvocationID;
    if (id.x >= blocksX || id.y >= blocksY) return false;
    uint words = (BC1 || BC4) ? 2u : 4u;
    uint at = offset + id.z * sliceStride + id.y * rowStride + id.x * words;
    block = uvec4(src[at], src[at + 1u], 0u, 0u);
    if (words == 4u) block.zw = uvec2(src[at + 2u], src[at + 3u]);
    return true;
}

// BC2, BC3 and BC7 into pixels.
void texels() {
    if (BC2) {
        colors(2u);
        for (uint i = 0u; i < 16u; i++)
            pixels[i] = (pixels[i] & 0xffffffu) | ((bits(4u * i, 4u) * 17u) << 24);
    } else if (BC3) {
        colors(2u);
        uint alpha[16];
        channel(0u, false, alpha);
        for (int i = 0; i < 16; i++) pixels[i] = (pixels[i] & 0xffffffu) | (alpha[i] << 24);
    } else {
        bc7();
    }
}
