// What the class library of older players (Unity 2019) asks of the engine and newer ones write in C#,
// or ask with other parameters.
#include <cmath>
#include <cstdlib>
#include <ctime>

#include "helpers.h"
#include "icalls.h"
#include "marshal.h"

namespace clr {

namespace {

// ---- Decimal numbers: 96 bits, a power of ten to divide by, and a sign

struct Decimal { u32 flags, high, low, middle; };

// Wide enough for what a product or an alignment of two of them needs.
constexpr int LIMBS = 8;
struct Wide {
    u32 at[LIMBS] = {};
    bool zero() const { for (const u32 one : at) if (one) return false; return true; }
    bool fits() const { for (int n = 3; n < LIMBS; n++) if (at[n]) return false; return true; }
    void times(u32 factor, u32 more = 0) { u64 carry = more; for (u32& one : at) { carry += u64(one) * factor; one = u32(carry); carry >>= 32; } }
    u32 divide(u32 by) { u64 rest = 0; for (int n = LIMBS - 1; n >= 0; n--) { rest = rest << 32 | at[n]; at[n] = u32(rest / by); rest %= by; } return u32(rest); }
    void add(const Wide& other) { u64 carry = 0; for (int n = 0; n < LIMBS; n++) { carry += u64(at[n]) + other.at[n]; at[n] = u32(carry); carry >>= 32; } }
    void subtract(const Wide& other) { i64 carry = 0; for (int n = 0; n < LIMBS; n++) { carry += i64(at[n]) - other.at[n]; at[n] = u32(carry); carry >>= 32; } }
};
int compare(const Wide& a, const Wide& b) {
    for (int n = LIMBS - 1; n >= 0; n--) if (a.at[n] != b.at[n]) return a.at[n] < b.at[n] ? -1 : 1;
    return 0;
}

struct Value { Wide size; int scale = 0; bool negative = false; };

Value read(const Decimal& from) {
    Value value;
    value.size.at[0] = from.low;
    value.size.at[1] = from.middle;
    value.size.at[2] = from.high;
    value.scale = int(from.flags >> 16 & 0xFF);
    value.negative = from.flags >> 31;
    return value;
}

// Drops digits after the point, to the nearest and to the even one in the middle.
void shorten(Wide& size, int digits, bool more = false) {
    u32 last = 0;
    bool before = more;
    for (int n = 0; n < digits; n++) {
        before = before || last;
        last = size.divide(10);
    }
    if (last > 5 || (last == 5 && (before || size.at[0] & 1))) size.times(1, 1);
}

// Brings a result into the form there is room for; "more" tells that something lies beyond its last digit.
void put(Decimal* to, Value value, bool more = false) {
    int drop = 0;
    for (Wide probe = value.size; value.scale - drop > 28 || !probe.fits(); drop++) {
        if (drop == value.scale) raise("OverflowException", "Value was either too large or too small for a Decimal.");
        probe.divide(10);
    }
    Wide size = value.size;
    if (drop || more) shorten(size, drop, more);
    // Rounding up may have made it one digit too long.
    if (!size.fits()) {
        if (drop == value.scale) raise("OverflowException", "Value was either too large or too small for a Decimal.");
        size = value.size;
        shorten(size, ++drop, more);
    }
    *to = {u32(value.scale - drop) << 16 | (value.negative ? 0x80000000u : 0), size.at[2], size.at[0], size.at[1]};
}

void align(Value& a, Value& b) {
    for (; a.scale < b.scale; a.scale++) a.size.times(10);
    for (; b.scale < a.scale; b.scale++) b.size.times(10);
}

void addOrSubtract(Decimal* first, const Decimal* second, u8 sign) {
    Value a = read(*first), b = read(*second);
    if (sign) b.negative = !b.negative;
    align(a, b);
    if (a.negative == b.negative) a.size.add(b.size);
    else if (compare(a.size, b.size) >= 0) a.size.subtract(b.size);
    else {
        b.size.subtract(a.size);
        a.size = b.size;
        a.negative = b.negative;
    }
    put(first, a);
}

i32 order(const Decimal* first, const Decimal* second) {
    Value a = read(*first), b = read(*second);
    align(a, b);
    if (a.size.zero() && b.size.zero()) return 0;
    if (a.negative != b.negative) return a.negative ? -1 : 1;
    const int by = compare(a.size, b.size);
    return a.negative ? -by : by;
}

void multiply(Decimal* first, const Decimal* second) {
    const Value a = read(*first), b = read(*second);
    Value made;
    for (int n = 0; n < 3; n++) {
        u64 carry = 0;
        for (int m = 0; n + m < LIMBS; m++) {
            carry += made.size.at[n + m] + (m < 3 ? u64(a.size.at[n]) * b.size.at[m] : 0);
            made.size.at[n + m] = u32(carry);
            carry >>= 32;
        }
    }
    made.scale = a.scale + b.scale;
    made.negative = a.negative != b.negative;
    put(first, made);
}

void divide(Decimal* first, const Decimal* second) {
    const Value a = read(*first), b = read(*second);
    if (b.size.zero()) raise("DivideByZeroException", "Attempted to divide by zero.");
    Value made;
    made.scale = a.scale - b.scale;
    made.negative = a.negative != b.negative;
    Wide rest;
    for (int bit = 95; bit >= 0; bit--) {
        rest.times(2, a.size.at[bit / 32] >> (bit % 32) & 1);
        made.size.times(2);
        if (compare(rest, b.size) >= 0) {
            rest.subtract(b.size);
            made.size.at[0] |= 1;
        }
    }
    // Digit by digit, as long as something is left over and there is room for it.
    while (made.scale < 0 || (!rest.zero() && made.scale < 28)) {
        Wide next = made.size, left = rest;
        left.times(10);
        u32 digit = 0;
        for (; compare(left, b.size) >= 0; digit++) left.subtract(b.size);
        next.times(10, digit);
        if (!next.fits()) {
            if (made.scale < 0) raise("OverflowException", "Value was either too large or too small for a Decimal.");
            break;
        }
        made.size = next;
        rest = left;
        made.scale++;
    }
    Wide twice = rest;
    twice.times(2);
    const int half = compare(twice, b.size);
    if (half > 0 || (half == 0 && made.size.at[0] & 1)) made.size.times(1, 1);
    put(first, made);
}

// What is after the point goes; tells whether there was something.
bool cut(Value& value) {
    bool something = false;
    for (; value.scale; value.scale--) if (value.size.divide(10)) something = true;
    return something;
}

void roundDown(Decimal* number) {
    Value value = read(*number);
    if (cut(value) && value.negative) value.size.times(1, 1);
    put(number, value);
}
void truncate(Decimal* number) {
    Value value = read(*number);
    cut(value);
    put(number, value);
}
void roundTo(Decimal* number, i32 decimals) {
    Value value = read(*number);
    if (value.scale <= decimals) return;
    shorten(value.size, value.scale - decimals);
    value.scale = decimals;
    put(number, value);
}
i32 toInt(Decimal number) {
    Value value = read(number);
    shorten(value.size, value.scale);
    const u32 size = value.size.at[0];
    if (value.size.at[1] || value.size.at[2] || size > (value.negative ? 0x80000000u : 0x7FFFFFFFu)) raise("OverflowException", "Value was either too large or too small for an Int32.");
    return value.negative ? i32(0u - size) : i32(size);
}
double toDouble(Decimal number) {
    const Value value = read(number);
    const double whole = double(value.size.at[2]) * 18446744073709551616.0 + double(u64(value.size.at[1]) << 32 | value.size.at[0]);
    const double made = whole / std::pow(10.0, value.scale);
    return value.negative ? -made : made;
}
i32 hashOf(const Decimal* number) {
    const double value = toDouble(*number);
    if (value == 0) return 0;
    const u64 bits = std::bit_cast<u64>(value);
    return i32(u32(bits) ^ u32(bits >> 32));
}

// From digits, of which the first stands "scale" places before the point.
bool fromDigits(const char* digits, int count, int scale, bool negative, Decimal* to) {
    Value value;
    value.negative = negative;
    int at = 0, taken = 0;
    // 29 digits are what 96 bits hold at most.
    for (; at < count || at < scale; at++) {
        if (at >= scale && (value.scale >= 28)) break;
        Wide next = value.size;
        next.times(10, at < count ? u32(digits[at] - '0') : 0);
        if (!next.fits()) break;
        value.size = next;
        taken++;
        if (at >= scale) value.scale++;
    }
    if (taken < scale) return false;
    // Places between the point and the first digit.
    for (int n = scale; n < 0 && value.scale < 28; n++) value.scale++;
    const int lost = scale < 0 ? -scale : 0;
    if (lost + taken > 28 && scale < 0) {
        for (int n = lost + taken; n > 28; n--) value.size.divide(10);
    } else if (at < count && digits[at] >= '5') {
        bool beyond = false;
        for (int n = at + 1; n < count; n++) if (digits[n] != '0') beyond = true;
        if (digits[at] > '5' || beyond || value.size.at[0] & 1) value.size.times(1, 1);
        if (!value.size.fits()) {
            if (!value.scale) return false;
            value.size.divide(10);
            value.scale--;
        }
    }
    *to = {u32(value.scale) << 16 | (negative ? 0x80000000u : 0), value.size.at[2], value.size.at[0], value.size.at[1]};
    return true;
}

// Of a number with a point as many digits count as it holds for sure.
void fromReal(Decimal* to, double value, int sure) {
    if (!std::isfinite(value) || std::fabs(value) >= 79228162514264337593543950336.0) raise("OverflowException", "Value was either too large or too small for a Decimal.");
    char text[40];
    snprintf(text, sizeof(text), "%.*e", sure - 1, std::fabs(value));
    char digits[40];
    int count = 0;
    const char* at = text;
    for (; *at && *at != 'e'; at++) if (*at >= '0' && *at <= '9') digits[count++] = *at;
    const int scale = atoi(at + 1) + 1;
    while (count > 1 && digits[count - 1] == '0') count--;
    if (value == 0 || scale < -28) *to = {};
    else if (!fromDigits(digits, count, scale, value < 0, to)) raise("OverflowException", "Value was either too large or too small for a Decimal.");
}

// ---- What a parser of numbers has read

struct Number { i32 precision, scale, sign; char16 digits[1]; };

bool numberToDecimal(const Number* number, Decimal* to) {
    std::string digits;
    for (const char16* at = number->digits; *at; at++) digits += char(*at);
    if (digits.empty()) {
        *to = {u32(number->scale < 0 ? std::min(-number->scale, 28) : 0) << 16 | (number->sign ? 0x80000000u : 0), 0, 0, 0};
        return true;
    }
    if (number->scale > 29) return false;
    if (number->scale < -29) { *to = {}; return true; }
    return fromDigits(digits.c_str(), int(digits.size()), number->scale, number->sign != 0, to);
}
bool numberToDouble(const Number* number, double* to) {
    std::string text = number->sign ? "-0." : "0.";
    for (const char16* at = number->digits; *at; at++) text += char(*at);
    text += format("e%d", number->scale);
    const double made = strtod(text.c_str(), nullptr);
    *to = made;
    return std::isfinite(made);
}

// ---- What the formatter of numbers reads: the powers of two as powers of ten

struct FormatterTables {
    u64 mantissas[2048];    // 2^(e - 1011) / 10^tens[e], rounded up
    i32 tens[2048];
    char16 lower[17], upper[17];
    i64 powers[19];
    i32 hex[100];
    FormatterTables() {
        for (int e = 0; e < 2048; e++) {
            const int ten = int(std::floor((e - 1075) * std::log10(2.0))) + 1, two = e - 1011;
            tens[e] = ten;
            std::vector<u32> number{1};
            const auto times = [&](u32 factor) {
                u64 carry = 0;
                for (u32& one : number) { carry += u64(one) * factor; one = u32(carry); carry >>= 32; }
                if (carry) number.push_back(u32(carry));
            };
            bool more = false;
            if (ten > 0) {
                for (int n = 0; n < two; n++) times(2);
                for (int n = 0; n < ten; n++) {
                    u64 rest = 0;
                    for (size_t at = number.size(); at--;) { rest = rest << 32 | number[at]; number[at] = u32(rest / 10); rest %= 10; }
                    if (rest) more = true;
                }
            } else {
                for (int n = 0; n < -ten; n++) times(10);
                for (int n = 0; n < two; n++) times(2);
                for (int n = two; n < 0; n++) {
                    u32 carry = 0;
                    for (size_t at = number.size(); at--;) { const u32 one = number[at]; number[at] = one >> 1 | carry << 31; carry = one & 1; }
                    if (carry) more = true;
                }
            }
            number.resize(std::max<size_t>(number.size(), 2));
            const u64 made = u64(number[1]) << 32 | number[0];
            mantissas[e] = made + (more && made != ~0ull);
        }
        for (int n = 0; n < 17; n++) { lower[n] = char16("0123456789abcdef"[n]); upper[n] = char16("0123456789ABCDEF"[n]); }
        i64 power = 1;
        for (i64& one : powers) { one = power; if (power < 1000000000000000000) power *= 10; }
        for (int n = 0; n < 100; n++) hex[n] = n / 10 << 4 | n % 10;
    }
};
void formatterTables(const u64** mantissas, const i32** tens, const char16** lower, const char16** upper, const i64** powers, const i32** hex) {
    static const FormatterTables* const all = new FormatterTables;
    *mantissas = all->mantissas;
    *tens = all->tens;
    *lower = all->lower;
    *upper = all->upper;
    *powers = all->powers;
    *hex = all->hex;
}

// ---- Memory, events and the rest

u8* byteOf(Array* array, i32 index) {
    if (!array) raiseNull("array");
    if (index < 0 || u64(index) >= u64(array->length) * array->cls()->elementSize) raise("ArgumentOutOfRangeException");
    return array->data + index;
}
void checkRange(const Array* array, i32 start, i32 count) {
    if (!array) raiseNull("array");
    if (start < 0 || count < 0 || u64(start) + u64(count) > array->length) raise("ArgumentOutOfRangeException");
}

bool timeZone(i32 year, Array** data, Array** names, bool* inverted) {
    // How far the clock of this day is from the one of Greenwich; changes for summer are left out.
    const time_t now = time(nullptr);
    tm there = *gmtime(&now);
    there.tm_isdst = -1;
    const i64 offset = i64(difftime(now, mktime(&there)));
    store(data, newArray(known.i8, 4));
    reinterpret_cast<i64*>((*data)->data)[2] = offset * 10000000;
    store(names, newArray(known.string, 2));
    for (int n = 0; n < 2; n++) store(&(*names)->items<Object*>()[n], static_cast<Object*>(newString("Local")));
    *inverted = false;
    return true;
}

const char16* charsOf(const String* text) { return text ? text->chars : nullptr; }
i32 lengthOf(const String* text) { return text ? text->length : 0; }

const Internal all[] = {
    INTERNAL("System.Decimal::FCallAddSub", (Decimal* a, const Decimal* b, u8 sign) -> void { addOrSubtract(a, b, sign); }),
    INTERNAL("System.Decimal::FCallCompare", (const Decimal* a, const Decimal* b) -> i32 { return order(a, b); }),
    INTERNAL("System.Decimal::FCallMultiply", (Decimal* a, const Decimal* b) -> void { multiply(a, b); }),
    INTERNAL("System.Decimal::FCallDivide", (Decimal* a, const Decimal* b) -> void { divide(a, b); }),
    INTERNAL("System.Decimal::FCallFloor", (Decimal* number) -> void { roundDown(number); }),
    INTERNAL("System.Decimal::FCallTruncate", (Decimal* number) -> void { truncate(number); }),
    INTERNAL("System.Decimal::FCallRound", (Decimal* number, i32 decimals) -> void { roundTo(number, decimals); }),
    INTERNAL("System.Decimal::FCallToInt32", (Decimal number) -> i32 { return toInt(number); }),
    INTERNAL("System.Decimal::ToDouble", (Decimal number) -> double { return toDouble(number); }),
    INTERNAL("System.Decimal::ToSingle", (Decimal number) -> float { return float(toDouble(number)); }),
    INTERNAL("System.Decimal::GetHashCode", (const Decimal* number) -> i32 { return hashOf(number); }),
    INTERNAL("System.Decimal::.ctor(single)", (Decimal* made, float value) -> void { fromReal(made, value, 7); }),
    INTERNAL("System.Decimal::.ctor(double)", (Decimal* made, double value) -> void { fromReal(made, value, 15); }),
    INTERNAL("System.Number::NumberBufferToDecimal", (const Number* number, Decimal* to) -> bool { return numberToDecimal(number, to); }),
    INTERNAL("System.Number::NumberBufferToDouble", (const Number* number, double* to) -> bool { return numberToDouble(number, to); }),

    INTERNAL("System.NumberFormatter::GetFormatterTables", (const u64** mantissas, const i32** tens, const char16** lower, const char16** upper, const i64** powers, const i32** hex) -> void { formatterTables(mantissas, tens, lower, upper, powers, hex); }),
    INTERNAL("System.Buffer::_GetByte", (Array* array, i32 index) -> u8 { return *byteOf(array, index); }),
    INTERNAL("System.Buffer::_SetByte", (Array* array, i32 index, u8 value) -> void { *byteOf(array, index) = value; }),
    INTERNAL("System.Runtime.InteropServices.Marshal::copy_to_unmanaged", (Array* array, i32 start, void* to, i32 count) -> void {
        checkRange(array, start, count);
        const u32 size = array->cls()->elementSize;
        memcpy(to, array->data + size_t(start) * size, size_t(count) * size);
    }),
    INTERNAL("System.Runtime.InteropServices.Marshal::copy_from_unmanaged", (const void* from, i32 start, Array* array, i32 count) -> void {
        checkRange(array, start, count);
        const u32 size = array->cls()->elementSize;
        memcpy(array->data + size_t(start) * size, from, size_t(count) * size);
    }),

    INTERNAL("System.Exception::nIsTransient", (i32) -> bool { return false; }),
    INTERNAL("System.Exception::GetMethodFromStackTrace", (Object*) -> Object* { return nullptr; }),
    // The text is only there to make the message of an exception richer.
    INTERNAL("System.MissingMemberException::FormatSignature", (Array*) -> Object* { return newString(""); }),
    // What a key is made of: compared byte by byte, so capitals go first where they do not count.
    INTERNAL("System.Globalization.CompareInfo::assign_sortkey", (Object*, Object* key, String* source, u32 options) -> void {
        const bool ignoreCase = options & 0x10000001;
        const size_t length = source ? size_t(source->length) : 0;
        Array* const bytes = newArray(known.u1, length * 2);
        for (size_t n = 0; n < length; n++) {
            char16 c = source->chars[n];
            if (ignoreCase && c >= 'A' && c <= 'Z') c = char16(c + 32);
            bytes->data[n * 2] = u8(c >> 8);
            bytes->data[n * 2 + 1] = u8(c);
        }
        store(&key->at<Object*>(fieldOf(key->cls(), "key")->offset), static_cast<Object*>(bytes));
    }),
    INTERNAL("System.TimeSpan::LegacyFormatMode", () -> bool { return false; }),
    INTERNAL("System.CurrentSystemTimeZone::GetTimeZoneData", (i32 year, Array** data, Array** names, bool* inverted) -> bool { return timeZone(year, data, names, inverted); }),
    INTERNAL("System.Threading.ThreadPool::IsThreadPoolHosted", () -> bool { return false; }),
    INTERNAL("System.Threading.ThreadPool::BindIOCompletionCallbackNative", (iptr) -> bool { return true; }),

    INTERNAL("System.Threading.Mutex::CreateMutex_internal", (bool owned, String* name, bool* made) -> sys::Handle { return sys::newMutex(owned, charsOf(name), lengthOf(name), made); }),
    INTERNAL("System.Threading.Mutex::OpenMutex_internal", (String* name, u32 rights, i32* error) -> sys::Handle { return sys::openNamed(1, charsOf(name), lengthOf(name), rights, error); }),
    INTERNAL("System.Threading.NativeEventCalls::CreateEvent_internal", (bool manual, bool set, String* name, i32* error) -> sys::Handle { return sys::newEvent(manual, set, charsOf(name), lengthOf(name), error); }),
    INTERNAL("System.Threading.NativeEventCalls::OpenEvent_internal", (String* name, u32 rights, i32* error) -> sys::Handle { return sys::openNamed(0, charsOf(name), lengthOf(name), rights, error); }),
    INTERNAL("System.Threading.Semaphore::CreateSemaphore_internal", (i32 count, i32 most, String* name, i32* error) -> sys::Handle { return sys::newSemaphore(count, most, charsOf(name), lengthOf(name), error); }),
    INTERNAL("System.Threading.Semaphore::OpenSemaphore_internal", (String* name, u32 rights, i32* error) -> sys::Handle { return sys::openNamed(2, charsOf(name), lengthOf(name), rights, error); }),
};

// ---- The same for the library of old players, which asks with numbers of its own

// Rounds away digits, half of one going away from zero as in writing a number out.
void roundForText(Value& value, int drop) {
    u32 last = 0;
    for (int n = 0; n < drop; n++) last = value.size.divide(10);
    if (last >= 5) value.size.times(1, 1);
    value.scale -= drop;
}
std::string digitsOf(Wide size) {
    std::string out;
    while (!size.zero()) out.insert(out.begin(), char('0' + size.divide(10)));
    return out;
}
void writeDecimal(const Decimal* number, i32 digits, i32 decimals, Array* to, i32* point, i32* negative) {
    Value value = read(*number);
    if (digits > 0) {
        const int length = int(digitsOf(value.size).size());
        if (length > digits) roundForText(value, length - digits);
    } else if (decimals >= 0 && value.scale > decimals) {
        roundForText(value, value.scale - decimals);
    }
    std::string text = digitsOf(value.size);
    *point = text.empty() ? 1 : i32(text.size()) - value.scale;
    *negative = value.negative && !text.empty();
    while (text.size() > 1 && text.back() == '0') text.pop_back();
    char16* const out = to->items<char16>();
    memset(out, 0, size_t(to->length) * 2);
    for (size_t n = 0; n < text.size() && n + 1 < to->length; n++) out[n] = char16(text[n]);
}
i32 readDecimal(Decimal* to, const String* digits, u32 point, i32 negative) {
    std::string text;
    for (i32 n = 0; digits && n < digits->length; n++) text += char(digits->chars[n]);
    if (text.empty()) { *to = {}; return 0; }
    return fromDigits(text.c_str(), int(text.size()), i32(point), negative != 0, to) ? 0 : 2;
}
i32 whole64(const Decimal* number, u64* result, bool withSign) {
    Value value = read(*number);
    cut(value);
    const u64 size = u64(value.size.at[1]) << 32 | value.size.at[0];
    if (value.size.at[2] || (withSign ? size > (value.negative ? 0x8000000000000000ull : 0x7FFFFFFFFFFFFFFFull) : value.negative && size)) return 2;
    *result = value.negative ? 0 - size : size;
    return 0;
}

const Internal older[] = {
    INTERNAL("System.CurrentSystemTimeZone::GetTimeZoneData(int,long[]&,string[]&)", (i32 year, Array** data, Array** names) -> bool { bool inverted; return timeZone(year, data, names, &inverted); }),
    INTERNAL("System.Decimal::decimal2UInt64", (const Decimal* number, u64* result) -> i32 { return whole64(number, result, false); }),
    INTERNAL("System.Decimal::decimal2Int64", (const Decimal* number, u64* result) -> i32 { return whole64(number, result, true); }),
    INTERNAL("System.Decimal::decimalIncr", (Decimal* a, const Decimal* b) -> i32 { addOrSubtract(a, b, 0); return 0; }),
    INTERNAL("System.Decimal::decimal2string", (const Decimal* number, i32 digits, i32 decimals, Array* to, i32, i32* point, i32* negative) -> i32 { writeDecimal(number, digits, decimals, to, point, negative); return 0; }),
    INTERNAL("System.Decimal::string2decimal", (Decimal* to, const String* digits, u32 point, i32 negative) -> i32 { return readDecimal(to, digits, point, negative); }),
    INTERNAL("System.Decimal::decimalSetExponent", (Decimal* number, i32 by) -> i32 {
        const i32 scale = i32(number->flags >> 16 & 0xFF) - by;
        if (scale < 0 || scale > 28) return 2;
        number->flags = (number->flags & 0x80000000u) | u32(scale) << 16;
        return 0;
    }),
    INTERNAL("System.Decimal::decimal2double", (const Decimal* number) -> double { return toDouble(*number); }),
    INTERNAL("System.Decimal::decimalFloorAndTrunc", (Decimal* number, i32 down) -> void { if (down) roundDown(number); else truncate(number); }),
    INTERNAL("System.Decimal::decimalMult", (Decimal* a, const Decimal* b) -> i32 { multiply(a, b); return 0; }),
    INTERNAL("System.Decimal::decimalDiv", (Decimal* to, const Decimal* a, const Decimal* b) -> i32 { Decimal made = *a; divide(&made, b); *to = made; return 0; }),
    INTERNAL("System.Decimal::decimalIntDiv", (Decimal* to, const Decimal* a, const Decimal* b) -> i32 { Decimal made = *a; divide(&made, b); truncate(&made); *to = made; return 0; }),
    INTERNAL("System.Decimal::decimalCompare", (const Decimal* a, const Decimal* b) -> i32 { return order(a, b); }),
};

} // namespace

void addOlderInternals() {
    addInternals(all, std::size(all));
    addInternals(older, std::size(older));
}

} // namespace clr
