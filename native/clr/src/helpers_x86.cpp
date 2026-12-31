// What x86 code calls for operations that are not worth writing out: 64-bit division and the like.
#include "backend.h"
#include "helpers.h"
#include "threads.h"
#include "x86.h"

#if CLR_X86
#include <cmath>

namespace clr::x86help {

i64 divide(i64 a, i64 b) { return b == -1 ? i64(0 - u64(a)) : a / b; }
i64 rest(i64 a, i64 b) { return b == -1 ? 0 : a % b; }
u64 divideU(u64 a, u64 b) { return a / b; }
u64 restU(u64 a, u64 b) { return a % b; }

i64 mulHigh(i64 a, i64 b) {
    const u64 x = u64(a), y = u64(b);
    const u64 xl = u32(x), xh = x >> 32, yl = u32(y), yh = y >> 32;
    const u64 low = xl * yl, one = xh * yl, two = xl * yh;
    const u64 middle = (low >> 32) + u32(one) + u32(two);
    u64 high = xh * yh + (one >> 32) + (two >> 32) + (middle >> 32);
    // From the product of the numbers without signs to the one with them.
    if (a < 0) high -= y;
    if (b < 0) high -= x;
    return i64(high);
}
i64 mulOvf(i64 a, i64 b) {
    const u64 low = u64(a) * u64(b);
    const i64 high = mulHigh(a, b);
    if (high != (i64(low) < 0 ? -1 : 0)) help::raiseOverflow();
    return i64(low);
}
u64 mulOvfU(u64 a, u64 b) {
    u64 high = u64(mulHigh(i64(a), i64(b)));
    if (i64(a) < 0) high += b;
    if (i64(b) < 0) high += a;
    if (high) help::raiseOverflow();
    return a * b;
}

i32 toInt(double value) {
    if (value != value) return 0;
    if (value <= -2147483648.0) return INT32_MIN;
    if (value >= 2147483647.0) return INT32_MAX;
    return i32(value);
}
u32 toUInt(double value) {
    if (!(value > 0)) return 0;
    if (value >= 4294967295.0) return UINT32_MAX;
    return u32(value);
}
i64 toLong(double value) {
    if (value != value) return 0;
    if (value <= -9223372036854775808.0) return INT64_MIN;
    if (value >= 9223372036854775808.0) return INT64_MAX;
    return i64(value);
}
u64 toULong(double value) {
    if (!(value > 0)) return 0;
    if (value >= 18446744073709551616.0) return UINT64_MAX;
    return u64(value);
}
double fromULong(u64 value) { return double(value); }
float fromULongF(u64 value) { return float(value); }

double floorD(double value) { return std::floor(value); }
double ceilD(double value) { return std::ceil(value); }
double truncD(double value) { return std::trunc(value); }
double roundD(double value) { return std::nearbyint(value); }
float floorF(float value) { return std::floor(value); }
float ceilF(float value) { return std::ceil(value); }
float truncF(float value) { return std::trunc(value); }
float roundF(float value) { return std::nearbyint(value); }

template <class T> static T least(T a, T b) {
    if (a != a || b != b) return a + b;
    if (a == b) return std::signbit(a) ? a : b;
    return a < b ? a : b;
}
template <class T> static T most(T a, T b) {
    if (a != a || b != b) return a + b;
    if (a == b) return std::signbit(a) ? b : a;
    return a > b ? a : b;
}
double minD(double a, double b) { return least(a, b); }
double maxD(double a, double b) { return most(a, b); }
float minF(float a, float b) { return least(a, b); }
float maxF(float a, float b) { return most(a, b); }
double fmaD(double a, double b, double c) { return std::fma(a, b, c); }
float fmaF(float a, float b, float c) { return std::fma(a, b, c); }

// cmpxchg8b does it, and takes places that are not aligned to 8 as well.
i64 compareExchange(i64* at, i64 value, i64 comparand) { return __sync_val_compare_and_swap(at, comparand, value); }
i64 exchange(i64* at, i64 value) {
    for (i64 seen = *at;;) {
        const i64 was = compareExchange(at, value, seen);
        if (was == seen) return was;
        seen = was;
    }
}
i64 add(i64* at, i64 value) {
    for (i64 seen = *at;;) {
        const i64 was = compareExchange(at, i64(u64(seen) + u64(value)), seen);
        if (was == seen) return was;
        seen = was;
    }
}

Object* allocate(VTable* table) {
    checkEnding();
    return help::make(table);
}

} // namespace clr::x86help
#endif
