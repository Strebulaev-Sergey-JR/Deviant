#include "extended.h"

namespace cpu::extended {

namespace {

using Wide = unsigned __int128;

constexpr int BIAS = 16383, LOWEST = -16382, HIGHEST = 16383;

bool isSpecial(const Number& n) { return (n.top & 0x7FFF) == 0x7FFF; }
bool isNothing(const Number& n) { return !isSpecial(n) && !n.mantissa; }

// mantissa * 2^(exponent - 63), with the highest bit of the mantissa set.
struct Parts {
    bool sign;
    int exponent;
    uint64_t mantissa;
};

// Of a finite number that is not zero.
Parts unpack(const Number& n) {
    const int field = n.top & 0x7FFF;
    const int up = __builtin_clzll(n.mantissa);
    return {bool(n.top >> 15), (field ? field : 1) - BIAS - up, n.mantissa << up};
}

int zerosAbove(Wide value) {
    const uint64_t high = uint64_t(value >> 64);
    return high ? __builtin_clzll(high) : 64 + __builtin_clzll(uint64_t(value));
}

// Down by so many bits, and the lowest bit tells whether anything was lost.
Wide shiftedDown(Wide value, int by) {
    if (by <= 0) return value;
    if (by >= 128) return Wide(value != 0);
    return value >> by | Wide((value & ((Wide(1) << by) - 1)) != 0);
}

// `value` is mantissa * 2^(exponent - 127), with the highest bit of the mantissa set.
Number rounded(bool sign, int exponent, Wide mantissa, uint32_t control) {
    const uint32_t precision = control >> 8 & 3, rounding = control >> 10 & 3;
    const int bits = precision == 0 ? 24 : precision == 2 ? 53 : 64;
    if (exponent < LOWEST) {
        mantissa = shiftedDown(mantissa, LOWEST - exponent);
        exponent = LOWEST;
    }
    const int drop = 128 - bits;
    const Wide rest = mantissa & ((Wide(1) << drop) - 1), half = Wide(1) << (drop - 1);
    uint64_t kept = uint64_t(mantissa >> drop);
    const bool up = rounding == 0 ? rest > half || (rest == half && (kept & 1))
        : rounding == 1 ? sign && rest != 0
        : rounding == 2 ? !sign && rest != 0
                        : false;
    if (up) {
        kept++;
        if (bits == 64 ? kept == 0 : (kept >> bits) != 0) {
            kept = 1ull << (bits - 1);
            exponent++;
        }
    }
    const uint16_t minus = sign ? 0x8000 : 0;
    if (exponent > HIGHEST) {
        const bool stays = rounding == 3 || (rounding == 1 && !sign) || (rounding == 2 && sign);
        if (stays) return {~0ull << (64 - bits), uint16_t(minus | 0x7FFE)};
        return {1ull << 63, uint16_t(minus | 0x7FFF)};
    }
    const uint64_t whole = kept << (64 - bits);
    return {whole, uint16_t(minus | (whole >> 63 ? exponent + BIAS : 0))};
}

}  // namespace

bool add(const Number& a, const Number& b, uint32_t control, Number& result) {
    if (isSpecial(a) || isSpecial(b) || (isNothing(a) && isNothing(b))) return false;
    if (isNothing(a) || isNothing(b)) {
        const Parts only = unpack(isNothing(a) ? b : a);
        result = rounded(only.sign, only.exponent, Wide(only.mantissa) << 64, control);
        return true;
    }
    Parts x = unpack(a), y = unpack(b);
    if (y.exponent > x.exponent || (y.exponent == x.exponent && y.mantissa > x.mantissa)) {
        const Parts other = x;
        x = y;
        y = other;
    }
    const Wide large = Wide(x.mantissa) << 63, small = shiftedDown(Wide(y.mantissa) << 63, x.exponent - y.exponent);
    const Wide sum = x.sign == y.sign ? large + small : large - small;
    if (!sum) {
        result = {0, uint16_t((control >> 10 & 3) == 1 ? 0x8000 : 0)};
        return true;
    }
    const int up = zerosAbove(sum);
    result = rounded(x.sign, x.exponent + 1 - up, sum << up, control);
    return true;
}

bool multiply(const Number& a, const Number& b, uint32_t control, Number& result) {
    if (isSpecial(a) || isSpecial(b) || isNothing(a) || isNothing(b)) return false;
    const Parts x = unpack(a), y = unpack(b);
    const Wide product = Wide(x.mantissa) * y.mantissa;
    const int up = zerosAbove(product);
    result = rounded(x.sign != y.sign, x.exponent + y.exponent + 1 - up, product << up, control);
    return true;
}

bool divide(const Number& a, const Number& b, uint32_t control, Number& result) {
    if (isSpecial(a) || isSpecial(b) || isNothing(a) || isNothing(b)) return false;
    const Parts x = unpack(a), y = unpack(b);
    // Bit by bit, which asks nothing of any library.
    uint64_t rest = x.mantissa;
    Wide quotient = 0;
    if (rest >= y.mantissa) {
        rest -= y.mantissa;
        quotient = 1;
    }
    for (int n = 0; n < 127; n++) {
        const bool over = rest >> 63;
        rest <<= 1;
        quotient <<= 1;
        if (over || rest >= y.mantissa) {
            rest -= y.mantissa;
            quotient |= 1;
        }
    }
    const int up = zerosAbove(quotient);
    result = rounded(x.sign != y.sign, x.exponent - y.exponent - up, quotient << up | Wide(rest != 0), control);
    return true;
}

bool squareRoot(const Number& a, uint32_t control, Number& result) {
    if (isSpecial(a) || isNothing(a) || a.top >> 15) return false;
    const Parts x = unpack(a);
    const bool odd = x.exponent & 1;
    Wide left = Wide(x.mantissa) << (odd ? 64 : 63), root = 0;
    for (Wide bit = Wide(1) << 126; bit; bit >>= 2) {
        if (left >= root + bit) {
            left -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }
    // A root is never half way between two, so this is enough to round by.
    const Wide tail = left > root ? (Wide(1) << 63 | 1) : Wide(left != 0);
    result = rounded(false, odd ? (x.exponent - 63) / 2 + 31 : x.exponent / 2, root << 64 | tail, control);
    return true;
}

int compare(const Number& a, const Number& b) {
    const auto noNumber = [](const Number& n) { return isSpecial(n) && (n.mantissa << 1) != 0; };
    if (noNumber(a) || noNumber(b)) return 2;
    const auto side = [](const Number& n) { return isNothing(n) ? 0 : n.top >> 15 ? -1 : 1; };
    const int left = side(a), right = side(b);
    if (left != right) return left < right ? -1 : 1;
    if (!left) return 0;
    const auto size = [](const Number& n) { return isSpecial(n) ? Parts{false, 1 << 20, 0} : unpack(n); };
    const Parts x = size(a), y = size(b);
    const int larger = x.exponent != y.exponent ? (x.exponent < y.exponent ? -1 : 1)
        : x.mantissa != y.mantissa ? (x.mantissa < y.mantissa ? -1 : 1)
                                   : 0;
    return left * larger;
}

Number ofWhole(int64_t value) {
    if (!value) return {};
    const uint64_t size = value < 0 ? 0 - uint64_t(value) : uint64_t(value);
    const int up = __builtin_clzll(size);
    return {size << up, uint16_t((value < 0 ? 0x8000 : 0) | (BIAS + 63 - up))};
}

int64_t toWhole(const Number& value, uint32_t rounding) {
    const int64_t none = int64_t(1ull << 63);
    if (isSpecial(value)) return none;
    if (!value.mantissa) return 0;
    const Parts x = unpack(value);
    if (x.exponent >= 63) return none;
    uint64_t whole = 0;
    bool up;
    if (x.exponent < -1) {
        up = (rounding == 1 && x.sign) || (rounding == 2 && !x.sign);
    } else {
        const int drop = 63 - x.exponent;  // 1 to 64
        const uint64_t half = 1ull << (drop - 1);
        const uint64_t rest = drop == 64 ? x.mantissa : x.mantissa & ((1ull << drop) - 1);
        whole = drop == 64 ? 0 : x.mantissa >> drop;
        up = rounding == 0 ? rest > half || (rest == half && (whole & 1))
            : rounding == 1 ? x.sign && rest != 0
            : rounding == 2 ? !x.sign && rest != 0
                            : false;
    }
    whole += up;
    // Just beyond the largest one this is the smallest by itself.
    return int64_t(x.sign ? 0 - whole : whole);
}

}  // namespace cpu::extended
