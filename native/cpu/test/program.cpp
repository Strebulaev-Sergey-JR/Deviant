// Ordinary work, compiled for x86 and run both ways. It uses whole numbers only.
#include <stdint.h>

extern "C" {
#if !__STDC_HOSTED__
void* memcpy(void* to, const void* from, __SIZE_TYPE__ count) {
    auto* t = static_cast<uint8_t*>(to);
    auto* f = static_cast<const uint8_t*>(from);
    while (count--) *t++ = *f++;
    return to;
}
void* memset(void* to, int value, __SIZE_TYPE__ count) {
    auto* t = static_cast<uint8_t*>(to);
    while (count--) *t++ = uint8_t(value);
    return to;
}
#else
void* memcpy(void* to, const void* from, __SIZE_TYPE__ count);
void* memset(void* to, int value, __SIZE_TYPE__ count);
#endif
uint32_t run(uint32_t which);
}

namespace {

uint32_t seed;
uint32_t random() { return seed = seed * 1664525 + 1013904223; }

uint8_t bytes[1 << 16];
uint32_t numbers[1 << 14];

uint32_t turn(uint32_t x, int by) { return x >> by | x << (32 - by); }

uint32_t hash() {
    // The rounds of SHA-256 with constants of our own.
    uint32_t s[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    for (uint32_t block = 0; block < sizeof(bytes) / 64; block++) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++) {
            const uint8_t* b = bytes + block * 64 + i * 4;
            w[i] = uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
        }
        for (int i = 16; i < 64; i++) {
            const uint32_t a = turn(w[i - 15], 7) ^ turn(w[i - 15], 18) ^ w[i - 15] >> 3;
            const uint32_t b = turn(w[i - 2], 17) ^ turn(w[i - 2], 19) ^ w[i - 2] >> 10;
            w[i] = w[i - 16] + a + w[i - 7] + b;
        }
        uint32_t v[8];
        for (int i = 0; i < 8; i++) v[i] = s[i];
        for (int i = 0; i < 64; i++) {
            const uint32_t one = turn(v[4], 6) ^ turn(v[4], 11) ^ turn(v[4], 25);
            const uint32_t x = v[7] + one + ((v[4] & v[5]) ^ (~v[4] & v[6])) + uint32_t(i) * 0x9E3779B9 + w[i];
            const uint32_t two = turn(v[0], 2) ^ turn(v[0], 13) ^ turn(v[0], 22);
            const uint32_t y = two + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            for (int k = 7; k > 0; k--) v[k] = v[k - 1];
            v[4] += x;
            v[0] = x + y;
        }
        for (int i = 0; i < 8; i++) s[i] += v[i];
    }
    uint32_t sum = 0;
    for (const uint32_t v : s) sum = sum * 31 + v;
    return sum;
}

void sort(uint32_t* from, uint32_t* to) {
    while (to - from > 1) {
        const uint32_t middle = from[(to - from) / 2];
        uint32_t *a = from, *b = to - 1;
        while (a <= b) {
            while (*a < middle) a++;
            while (*b > middle) b--;
            if (a <= b) {
                const uint32_t t = *a;
                *a++ = *b;
                *b-- = t;
            }
        }
        if (b + 1 - from < to - a) {
            sort(from, b + 1);
            from = a;
        } else {
            sort(a, to);
            to = b + 1;
        }
    }
}

uint32_t sorted() {
    const uint32_t count = sizeof(numbers) / 4;
    for (uint32_t i = 0; i < count; i++) numbers[i] = random();
    sort(numbers, numbers + count);
    uint32_t sum = 0;
    for (uint32_t i = 1; i < count; i++) sum = sum * 7 + numbers[i] + (numbers[i - 1] > numbers[i]) * 1000003;
    return sum;
}

uint32_t primes() {
    memset(bytes, 1, sizeof(bytes));
    uint32_t found = 0;
    for (uint32_t i = 2; i < sizeof(bytes); i++) {
        if (!bytes[i]) continue;
        found++;
        for (uint32_t k = i * 2; k < sizeof(bytes); k += i) bytes[k] = 0;
    }
    return found;
}

__attribute__((noinline)) uint32_t fibonacci(uint32_t n) { return n < 2 ? n : fibonacci(n - 1) + fibonacci(n - 2); }

// A small machine of its own: a table of jumps, and numbers of every size.
uint32_t machine() {
    int64_t a = 1;
    int32_t b = 2;
    int16_t c = 3;
    int8_t d = 4;
    for (uint32_t i = 0; i < 60000; i++) {
        switch (random() >> 28) {
            case 0: a += b; break;
            case 1: b -= int32_t(a); break;
            case 2: c = int16_t(c * d); break;
            case 3: d = int8_t(d + c); break;
            case 4: a ^= a << 13; break;
            case 5: a ^= int64_t(uint64_t(a) >> 7); break;
            case 6: b = b / ((c & 0x7FFF) | 1); break;
            case 7: b += int32_t(uint32_t(a) % 1000); break;
            case 8: c = int16_t(c >> (d & 7)); break;
            case 9: d = int8_t(-d); break;
            case 10: a *= b; break;
            case 11: b = b < 0 ? ~b : b + d; break;
            case 12: a -= c; break;
            case 13: c = int16_t(b >> 16); break;
            case 14: a = a > b ? a - b : b - a; break;
            default: d = int8_t(d ^ b); break;
        }
    }
    return uint32_t(a) ^ uint32_t(a >> 32) ^ uint32_t(b) ^ uint32_t(c) ^ uint32_t(d);
}

uint32_t add(uint32_t a, uint32_t b) { return a + b; }
uint32_t mix(uint32_t a, uint32_t b) { return a * 33 ^ b; }
uint32_t swap(uint32_t a, uint32_t b) { return __builtin_bswap32(a) - b; }
uint32_t (*const volatile functions[])(uint32_t, uint32_t) = {add, mix, swap};

uint32_t calls() {
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 100000; i++) sum = functions[i % 3](sum, i);
    return sum;
}

// Packs by finding what came before, and counts what is left.
uint32_t pack() {
    for (uint32_t i = 0; i < sizeof(bytes); i++) bytes[i] = uint8_t((random() >> 30) + (i >> 9));
    static uint32_t last[1 << 12];
    memset(last, 0, sizeof(last));
    uint32_t out = 0, sum = 0;
    for (uint32_t i = 0; i + 4 < sizeof(bytes);) {
        uint32_t four;
        memcpy(&four, bytes + i, 4);
        const uint32_t slot = four * 2654435761u >> 20, before = last[slot];
        last[slot] = i;
        uint32_t length = 0;
        if (before < i) while (i + length < sizeof(bytes) && length < 255 && bytes[before + length] == bytes[i + length]) length++;
        if (length >= 4) {
            sum = sum * 31 + (i - before) * length;
            i += length;
            out += 3;
        } else {
            sum = sum * 31 + bytes[i++];
            out++;
        }
    }
    return sum ^ out;
}

}  // namespace

extern "C" __attribute__((section(".text.run"))) uint32_t run(uint32_t which) {
    seed = 12345 + which;
    uint32_t result = 0;
    switch (which) {
        case 0:
            for (uint32_t i = 0; i < sizeof(bytes); i++) bytes[i] = uint8_t(random() >> 24);
            for (int i = 0; i < 10; i++) result += hash() + (bytes[i] = uint8_t(result));
            return result;
        case 1: return sorted();
        case 2: return primes();
        case 3: return fibonacci(25);
        case 4: return machine();
        case 5: return calls();
        case 6: return pack();
        default: return 0;
    }
}
