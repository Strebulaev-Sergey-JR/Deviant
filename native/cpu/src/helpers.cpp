// The parts of x86 too rare to be written out in place.
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "translator.h"

namespace cpu {

void helpFlagsToStack(State* state, uint32_t size) {
    const uint64_t flags = state->flags();
    state->gpr[4] -= size;
    memcpy(reinterpret_cast<void*>(state->gpr[4]), &flags, size);
}

void helpFlagsFromStack(State* state, uint32_t size) {
    uint64_t flags = 0;
    memcpy(&flags, reinterpret_cast<const void*>(state->gpr[4]), size);
    state->gpr[4] += size;
    state->setFlags(uint32_t(flags));
}

void helpLoadAh(State* state, uint32_t) {
    state->gpr[0] = (state->gpr[0] & ~0xFF00ull) | uint64_t(uint8_t(state->flags())) << 8;
}

void helpStoreAh(State* state, uint32_t) {
    state->setFlags((state->flags() & ~0xFFu) | (state->gpr[0] >> 8 & 0xFF));
}

void helpRotateThroughCarry(State* state, uint32_t sizeAndDirection) {
    const int size = sizeAndDirection & 0xFF, bits = 8 * size;
    const bool right = sizeAndDirection >> 8;
    const uint64_t mask = size == 8 ? ~0ull : (1ull << bits) - 1;
    uint64_t value = state->argument[0] & mask;
    const int count = int(state->argument[1] & (size == 8 ? 63 : 31)) % (bits + 1);
    uint32_t flags = state->flags();
    bool carry = flags & 1;
    for (int n = 0; n < count; n++) {
        if (right) {
            const bool out = value & 1;
            value = value >> 1 | uint64_t(carry) << (bits - 1);
            carry = out;
        } else {
            const bool out = value >> (bits - 1) & 1;
            value = (value << 1 | uint64_t(carry)) & mask;
            carry = out;
        }
    }
    if (count) {
        const bool top = value >> (bits - 1) & 1, below = value >> (bits - 2) & 1;
        const bool overflow = right ? top != below : top != carry;
        flags = (flags & ~0x801u) | uint32_t(carry) | uint32_t(overflow) << 11;
        state->setFlags(flags);
    }
    state->result = value;
}

void helpDivide(State* state, uint32_t isSigned) {
    const unsigned __int128 whole = (unsigned __int128)state->gpr[2] << 64 | state->gpr[0];
    const uint64_t by = state->argument[0];
    state->fault = 1;
    if (!by) return;
    if (isSigned) {
        const bool negative = state->gpr[2] >> 63, negativeBy = by >> 63;
        const unsigned __int128 size = negative ? -whole : whole;
        const uint64_t sizeBy = negativeBy ? 0 - by : by;
        const unsigned __int128 quotient = size / sizeBy;
        const uint64_t rest = uint64_t(size % sizeBy);
        const uint64_t largest = (1ull << 63) - (negative == negativeBy);
        if (quotient > largest) return;
        state->gpr[0] = negative != negativeBy ? 0 - uint64_t(quotient) : uint64_t(quotient);
        state->gpr[2] = negative ? 0 - rest : rest;
    } else {
        if (state->gpr[2] >= by) return;
        state->gpr[0] = uint64_t(whole / by);
        state->gpr[2] = uint64_t(whole % by);
    }
    state->fault = 0;
}

void helpCpuId(State* state, uint32_t wide) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    // Tells only of what is really here: SSE up to 4.2, MMX, the x87 unit, the time stamp, both
    // paired exchanges, conditional moves, counting of bits and swapping moves.
    switch (uint32_t(state->gpr[0])) {
        case 0: a = 1; b = 0x756E6547; d = 0x49656E69; c = 0x6C65746E; break;
        case 1: a = 0x000006F0; c = (wide ? 1u << 13 : 0) | 0x00D80201; d = 0x07808111; break;
        case 0x80000000: a = 0x80000001; break;
        case 0x80000001: c = 1u << 5; d = wide ? 1u << 29 : 0; break;
    }
    state->gpr[0] = a;
    state->gpr[3] = b;
    state->gpr[1] = c;
    state->gpr[2] = d;
}

void helpTimeStamp(State* state, uint32_t) {
    const uint64_t now = uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
    state->gpr[0] = uint32_t(now);
    state->gpr[2] = now >> 32;
}

void helpCheckSum(State* state, uint32_t size) {
    uint32_t sum = uint32_t(state->argument[1]);
    for (uint32_t n = 0; n < size; n++) {
        sum ^= uint8_t(state->argument[0] >> 8 * n);
        for (int bit = 0; bit < 8; bit++) sum = sum >> 1 ^ (sum & 1 ? 0x82F63B78 : 0);
    }
    state->result = sum;
}

// ---- Vectors ----

namespace {

struct Text {
    int32_t at[16];
    int length;
};

// The text instructions compare every character of one operand with every one of the other.
void compareText(State* state, uint32_t code, uint32_t how, const uint8_t* first, const uint8_t* second, bool wide) {
    const int count = how & 1 ? 8 : 16;
    const bool isSigned = how & 2, given = !(code & 2), index = code & 1;
    const auto read = [&](const uint8_t* from, uint64_t length) {
        Text t{};
        for (int n = 0; n < count; n++) {
            if (count == 16) t.at[n] = isSigned ? int8_t(from[n]) : from[n];
            else t.at[n] = isSigned ? int16_t(from[2 * n] | from[2 * n + 1] << 8) : from[2 * n] | from[2 * n + 1] << 8;
        }
        if (given) {
            int64_t signedLength = wide ? int64_t(length) : int32_t(length);
            if (signedLength < 0) signedLength = signedLength < -count ? count : -signedLength;
            t.length = int(signedLength > count ? count : signedLength);
        } else {
            for (t.length = 0; t.length < count && t.at[t.length]; t.length++) {}
        }
        return t;
    };
    const Text a = read(first, state->gpr[0]), b = read(second, state->gpr[2]);
    uint32_t found = 0;
    for (int n = 0; n < count; n++) {
        bool match = false;
        switch (how >> 2 & 3) {
            case 0:
                for (int k = 0; k < a.length; k++) match |= n < b.length && a.at[k] == b.at[n];
                break;
            case 1:
                for (int k = 0; k + 1 < a.length; k += 2) match |= n < b.length && b.at[n] >= a.at[k] && b.at[n] <= a.at[k + 1];
                break;
            case 2:
                match = n < a.length && n < b.length ? a.at[n] == b.at[n] : n >= a.length && n >= b.length;
                break;
            default:
                match = true;
                for (int k = 0; k + n < count && k < a.length; k++) match &= n + k < b.length && a.at[k] == b.at[n + k];
        }
        found |= uint32_t(match) << n;
    }
    const uint32_t all = (1u << count) - 1;
    if (how >> 4 & 1) found ^= how >> 5 & 1 ? (1u << b.length) - 1 : all;
    if (index) {
        state->gpr[1] = uint64_t(!found ? count : how >> 6 & 1 ? 31 - __builtin_clz(found) : __builtin_ctz(found));
    } else {
        uint8_t* to = state->vector[0];
        memset(to, 0, 16);
        if (how >> 6 & 1) {
            for (int n = 0; n < 16; n++) to[n] = found >> (count == 16 ? n : n / 2) & 1 ? 0xFF : 0;
        } else {
            memcpy(to, &found, 4);
        }
    }
    state->setFlags((state->flags() & 0x400) | uint32_t(found != 0) | uint32_t(b.length < count) << 6 |
        uint32_t(a.length < count) << 7 | (found & 1) << 11);
}

}  // namespace

void helpVector(State* state, uint32_t codeAndRegisters) {
    const uint32_t code = codeAndRegisters >> 16 & 0xFF, how = codeAndRegisters >> 8 & 0xFF;
    uint8_t* const to = state->vector[codeAndRegisters & 15];
    if (code == 0x41) {
        // The smallest of eight, and where it was.
        uint16_t from[8], result[8] = {};
        memcpy(from, state->operand, 16);
        result[0] = from[0];
        for (uint16_t n = 1; n < 8; n++) {
            if (from[n] >= result[0]) continue;
            result[0] = from[n];
            result[1] = n;
        }
        memcpy(to, result, 16);
    } else if (code == 0x42) {
        uint8_t a[16];
        uint16_t result[8] = {};
        memcpy(a, to, 16);
        for (uint32_t n = 0; n < 8; n++) {
            for (uint32_t k = 0; k < 4; k++) result[n] = uint16_t(result[n] + std::abs(a[(how >> 2 & 1) * 4 + n + k] - state->operand[(how & 3) * 4 + k]));
        }
        memcpy(to, result, 16);
    } else {
        // 60 to 63: a mask or an index, with the lengths given or marked by zero.
        compareText(state, code & 3, how, to, state->operand, codeAndRegisters >> 4 & 1);
    }
}

// ---- The x87 unit ----

namespace {

double number(const State* state, uint32_t n) {
    double value;
    memcpy(&value, &state->media[(state->top + n) & 7], 8);
    return value;
}

void setNumber(State* state, uint32_t n, double value) { memcpy(&state->media[(state->top + n) & 7], &value, 8); }

void push(State* state, double value) {
    state->top = (state->top - 1) & 7;
    setNumber(state, 0, value);
}

void pop(State* state, double value) {
    state->top = (state->top + 1) & 7;
    setNumber(state, 0, value);
}

void toExtended(double value, uint8_t* to) {
    uint64_t bits, whole;
    memcpy(&bits, &value, 8);
    uint16_t top = uint16_t(bits >> 48 & 0x8000);
    const uint32_t exponent = bits >> 52 & 0x7FF;
    const uint64_t rest = bits & ((1ull << 52) - 1);
    if (exponent == 0x7FF) {
        whole = 1ull << 63 | rest << 11;
        top |= 0x7FFF;
    } else if (exponent) {
        whole = 1ull << 63 | rest << 11;
        top |= uint16_t(exponent - 1023 + 16383);
    } else if (rest) {
        const int up = __builtin_clzll(rest);
        whole = rest << up;
        top |= uint16_t(16383 - 1023 + 12 - up);
    } else {
        whole = 0;
    }
    memcpy(to, &whole, 8);
    memcpy(to + 8, &top, 2);
}

double fromExtended(const uint8_t* from) {
    uint64_t whole;
    uint16_t top;
    memcpy(&whole, from, 8);
    memcpy(&top, from + 8, 2);
    const int exponent = top & 0x7FFF;
    double value;
    if (exponent == 0x7FFF) {
        const uint64_t bits = 0x7FF0000000000000 | (whole << 1 >> 12) | (whole << 1 ? 1ull << 51 : 0);
        memcpy(&value, &bits, 8);
    } else {
        value = std::ldexp(double(whole), exponent - 16383 - 63);
    }
    return top & 0x8000 ? -value : value;
}

constexpr uint32_t C0 = 0x100, C1 = 0x200, C2 = 0x400, C3 = 0x4000;

void remainder(State* state, bool nearest) {
    const double a = number(state, 0), b = number(state, 1);
    int quotient = 0;
    double result;
    if (nearest) {
        result = std::remquo(a, b, &quotient);
        if (quotient < 0) quotient = -quotient;
    } else {
        result = std::fmod(a, b);
        // Only the lowest three bits of the quotient are told.
        const double eight = std::fmod(std::fabs(a), 8 * std::fabs(b));
        if (std::isfinite(eight) && b != 0) quotient = int(eight / std::fabs(b));
        if (std::isfinite(eight) && quotient && eight < quotient * std::fabs(b)) quotient--;
    }
    setNumber(state, 0, result);
    state->status = (quotient & 4 ? C0 : 0) | (quotient & 2 ? C3 : 0) | (quotient & 1 ? C1 : 0);
}

void saveEnvironment(State* state, uint8_t* to) {
    // Whatever lies above the top is taken to be in use.
    uint32_t tags = 0;
    for (uint32_t n = 0; n < 8; n++) if (state->top == 0 || n < state->top) tags |= 3u << 2 * n;
    const uint32_t words[7] = {0xFFFF0000 | state->control, 0xFFFF0000 | state->status | state->top << 11, 0xFFFF0000 | tags, 0, 0, 0, 0xFFFF0000};
    memcpy(to, words, 28);
}

void loadEnvironment(State* state, const uint8_t* from) {
    uint32_t words[2];
    memcpy(words, from, 8);
    state->control = words[0] & 0xFFFF;
    state->status = words[1] & 0x4700;
    state->top = words[1] >> 11 & 7;
}

void saveAll(State* state, uint8_t* to) {
    memset(to, 0, 160);
    const uint16_t status = uint16_t(state->status | state->top << 11);
    memcpy(to, &state->control, 2);
    memcpy(to + 2, &status, 2);
    for (uint32_t n = 0; n < 8; n++) if (state->top && n >= state->top) to[4] |= uint8_t(1 << n);
    memcpy(to + 24, &state->vectorControl, 4);
    const uint32_t mask = 0xFFFF;
    memcpy(to + 28, &mask, 4);
    for (uint32_t n = 0; n < 8; n++) toExtended(number(state, n), to + 32 + 16 * n);
}

}  // namespace

void helpFloat(State* state, uint32_t what) {
    auto* const memory = reinterpret_cast<uint8_t*>(uintptr_t(state->argument[0]));
    const double a = number(state, 0), b = number(state, 1);
    switch (what) {
        case 0xE5: {
            uint32_t kind = std::isnan(a) ? C0 : std::isinf(a) ? C0 | C2 : a == 0 ? C3 : std::isnormal(a) ? C2 : C2 | C3;
            if (state->top == 0) kind = C0 | C3;
            state->status = kind | (std::signbit(a) ? C1 : 0);
            return;
        }
        case 0xF0: return setNumber(state, 0, std::expm1(a * 0.693147180559945309417));
        case 0xF1: return pop(state, b * std::log2(a));
        case 0xF2:
            setNumber(state, 0, std::tan(a));
            push(state, 1);
            state->status = 0;
            return;
        case 0xF3: return pop(state, std::atan2(b, a));
        case 0xF4: {
            if (a == 0) {
                setNumber(state, 0, -INFINITY);
                return push(state, a);
            }
            if (!std::isfinite(a)) {
                setNumber(state, 0, std::fabs(a));
                return push(state, a);
            }
            const double exponent = std::logb(a);
            setNumber(state, 0, exponent);
            return push(state, std::scalbn(a, -int(exponent)));
        }
        case 0xF5: return remainder(state, true);
        case 0xF8: return remainder(state, false);
        case 0xF9: return pop(state, b * std::log1p(a) * 1.44269504088896340736);
        case 0xFB:
            setNumber(state, 0, std::sin(a));
            push(state, std::cos(a));
            state->status = 0;
            return;
        case 0xFD: {
            const double by = std::trunc(b);
            if (std::isnan(b)) return setNumber(state, 0, b);
            return setNumber(state, 0, std::scalbn(a, by > 5000 ? 5000 : by < -5000 ? -5000 : int(by)));
        }
        case 0xFE: setNumber(state, 0, std::sin(a)); state->status = 0; return;
        case 0xFF: setNumber(state, 0, std::cos(a)); state->status = 0; return;
        case SAVE_ENVIRONMENT: return saveEnvironment(state, memory);
        case LOAD_ENVIRONMENT: return loadEnvironment(state, memory);
        case SAVE_FLOAT:
            saveEnvironment(state, memory);
            for (uint32_t n = 0; n < 8; n++) toExtended(number(state, n), memory + 28 + 10 * n);
            state->control = 0x37F;
            state->status = state->top = 0;
            return;
        case LOAD_FLOAT:
            loadEnvironment(state, memory);
            for (uint32_t n = 0; n < 8; n++) setNumber(state, n, fromExtended(memory + 28 + 10 * n));
            return;
        case SAVE_EXTENDED: return toExtended(a, memory);
        case LOAD_EXTENDED: return push(state, fromExtended(memory));
        case SAVE_ALL:
            saveAll(state, memory);
            memcpy(memory + 160, state->vector, 256);
            return;
        case LOAD_ALL: {
            uint16_t words[2];
            memcpy(words, memory, 4);
            state->control = words[0];
            state->status = words[1] & 0x4700;
            state->top = words[1] >> 11 & 7;
            uint32_t control;
            memcpy(&control, memory + 24, 4);
            state->setVectorControl(control);
            for (uint32_t n = 0; n < 8; n++) setNumber(state, n, fromExtended(memory + 32 + 16 * n));
            memcpy(state->vector, memory + 160, 256);
            return;
        }
        case SAVE_DECIMAL: {
            uint64_t digits = uint64_t(std::fabs(std::nearbyint(a)));
            for (int n = 0; n < 9; n++) {
                memory[n] = uint8_t(digits % 10 | digits / 10 % 10 << 4);
                digits /= 100;
            }
            memory[9] = std::signbit(a) ? 0x80 : 0;
            return;
        }
        case LOAD_DECIMAL: {
            uint64_t digits = 0;
            for (int n = 8; n >= 0; n--) digits = digits * 100 + uint64_t(memory[n] >> 4) * 10 + (memory[n] & 15);
            return push(state, memory[9] & 0x80 ? -double(digits) : double(digits));
        }
    }
}

}  // namespace cpu
