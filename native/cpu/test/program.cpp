// Ordinary work, compiled for x86 and run both ways.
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
uint32_t scripts(uint32_t which);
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

// The same with fractions.
float cells[2][1 << 12];
uint32_t bitsOf(double value) {
    uint64_t bits;
    memcpy(&bits, &value, 8);
    return uint32_t(bits) ^ uint32_t(bits >> 32);
}

uint32_t spread() {
    const uint32_t count = sizeof(cells[0]) / 4;
    for (uint32_t i = 0; i < count; i++) cells[0][i] = float(random() >> 16) / 65536.0f;
    for (int round = 0; round < 60; round++) {
        const float* from = cells[round & 1];
        float* to = cells[~round & 1];
        for (uint32_t i = 1; i + 1 < count; i++) to[i] = from[i] * 0.5f + (from[i - 1] + from[i + 1]) * 0.25f;
        to[0] = from[1];
        to[count - 1] = from[count - 2];
    }
    float sum = 0;
    for (uint32_t i = 0; i < count; i++) sum += cells[0][i];
    return bitsOf(sum);
}

double root(double x) {
#if defined(__x86_64__)
    asm("sqrtsd %0, %0" : "+x"(x));
#elif defined(__i386__)
    asm("fsqrt" : "+t"(x));
#else
    asm("fsqrt %d0, %d0" : "+w"(x));
#endif
    return x;
}

struct Point { double x, y, z, dx, dy, dz, weight; };

uint32_t planets() {
    static Point points[6];
    for (Point& p : points) {
        p.x = int32_t(random()) / 1e8;
        p.y = int32_t(random()) / 1e8;
        p.z = int32_t(random()) / 1e8;
        p.dx = p.dy = p.dz = 0;
        p.weight = (random() >> 20) / 100.0 + 1;
    }
    for (int step = 0; step < 1000; step++) {
        for (int a = 0; a < 6; a++) {
            for (int b = a + 1; b < 6; b++) {
                const double x = points[a].x - points[b].x, y = points[a].y - points[b].y, z = points[a].z - points[b].z;
                const double square = x * x + y * y + z * z + 0.01, force = 0.001 / (square * root(square));
                points[a].dx -= x * points[b].weight * force;
                points[a].dy -= y * points[b].weight * force;
                points[a].dz -= z * points[b].weight * force;
                points[b].dx += x * points[a].weight * force;
                points[b].dy += y * points[a].weight * force;
                points[b].dz += z * points[a].weight * force;
            }
        }
        for (Point& p : points) {
            p.x += p.dx * 0.001;
            p.y += p.dy * 0.001;
            p.z += p.dz * 0.001;
        }
    }
    double sum = 0;
    for (const Point& p : points) sum += p.x + p.y * 2 + p.z * 3;
    return bitsOf(sum);
}

uint32_t matrices() {
    static float a[24][24], b[24][24], c[24][24];
    for (int i = 0; i < 24; i++) for (int k = 0; k < 24; k++) {
        a[i][k] = float(int32_t(random()) >> 20) / 64.0f;
        b[i][k] = float(int32_t(random()) >> 20) / 64.0f;
    }
    float sum = 0;
    for (int round = 0; round < 12; round++) {
        for (int i = 0; i < 24; i++) for (int k = 0; k < 24; k++) {
            float value = 0;
            for (int n = 0; n < 24; n++) value += a[i][n] * b[n][k];
            c[i][k] = value;
        }
        for (int i = 0; i < 24; i++) for (int k = 0; k < 24; k++) a[i][k] = c[k][i] > 100 ? c[k][i] / 4096 : c[k][i] < -100 ? c[k][i] / 2048 : 1;
        sum += c[round][round];
    }
    return bitsOf(sum);
}

uint32_t picture() {
    int32_t inside = 0;
    for (int y = 0; y < 40; y++) for (int x = 0; x < 60; x++) {
        const double p = x / 20.0 - 2, q = y / 20.0 - 1;
        double a = 0, b = 0;
        int n = 0;
        while (n < 100 && a * a + b * b < 4) {
            const double t = a * a - b * b + p;
            b = 2 * a * b + q;
            a = t;
            n++;
        }
        inside = inside * 31 + n + int32_t(a * 100);
    }
    return uint32_t(inside);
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
        case 7: return spread();
        case 8: return planets();
        case 9: return matrices();
        case 10: return picture();
        default: return scripts(which - 11);
    }
}
