#include "system.h"

namespace clr::sys {

// Public keys of assemblies are told by the end of their SHA-1.
void sha1(const u8* data, size_t size, u8 out[20]) {
    u32 state[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    std::vector<u8> whole(data, data + size);
    whole.push_back(0x80);
    while (whole.size() % 64 != 56) whole.push_back(0);
    for (int shift = 56; shift >= 0; shift -= 8) whole.push_back(u8(u64(size) * 8 >> shift));
    const auto turn = [](u32 value, int by) { return value << by | value >> (32 - by); };
    for (size_t block = 0; block < whole.size(); block += 64) {
        u32 w[80];
        for (size_t n = 0; n < 16; n++) {
            const u8* const at = &whole[block + n * 4];
            w[n] = u32(at[0]) << 24 | u32(at[1]) << 16 | u32(at[2]) << 8 | at[3];
        }
        for (int n = 16; n < 80; n++) w[n] = turn(w[n - 3] ^ w[n - 8] ^ w[n - 14] ^ w[n - 16], 1);
        u32 a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
        for (int n = 0; n < 80; n++) {
            const u32 f = n < 20 ? (b & c) | (~b & d) : n < 40 || n >= 60 ? b ^ c ^ d : (b & c) | (b & d) | (c & d);
            const u32 k = n < 20 ? 0x5A827999 : n < 40 ? 0x6ED9EBA1 : n < 60 ? 0x8F1BBCDC : 0xCA62C1D6;
            const u32 next = turn(a, 5) + f + e + k + w[n];
            e = d;
            d = c;
            c = turn(b, 30);
            b = a;
            a = next;
        }
        state[0] += a; state[1] += b; state[2] += c; state[3] += d; state[4] += e;
    }
    for (int n = 0; n < 20; n++) out[n] = u8(state[n / 4] >> (24 - n % 4 * 8));
}

} // namespace clr::sys
