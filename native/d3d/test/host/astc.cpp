// Encodes pictures with src/astc.cpp, has another program decode them, and compares.
// Usage: astc ASTCENC_PROGRAM
#include "../../src/astc.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace gd;

constexpr uint32_t W = 510, H = 390;  // not whole blocks

struct Picture {
    const char* name;
    std::vector<uint8_t> texels;
    double wanted[3];  // decibels at least, in blocks of 4, 5 and 6
};

static uint32_t noise(uint32_t n) {
    n = (n ^ 61) ^ (n >> 16);
    n *= 9;
    n ^= n >> 4;
    n *= 0x27d4eb2d;
    return n ^ n >> 15;
}
static float soft(float x, float y) {
    auto at = [](int x, int y) { return float(noise(uint32_t(x * 7919 + y * 104729)) & 255) / 255; };
    int ix = int(std::floor(x)), iy = int(std::floor(y));
    float fx = x - float(ix), fy = y - float(iy);
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    return (at(ix, iy) * (1 - fx) + at(ix + 1, iy) * fx) * (1 - fy) + (at(ix, iy + 1) * (1 - fx) + at(ix + 1, iy + 1) * fx) * fy;
}

template <class F>
static std::vector<uint8_t> paint(F f) {
    std::vector<uint8_t> out(W * H * 4);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) {
            float c[4] = {0, 0, 0, 255};
            f(float(x), float(y), c);
            for (int k = 0; k < 4; k++) out[(y * W + x) * 4 + uint32_t(k)] = uint8_t(std::fmin(std::fmax(c[k], 0), 255) + 0.5f);
        }
    return out;
}

static double decibels(double squares) { return squares <= 0 ? 99 : 10 * std::log10(255.0 * 255.0 / (squares / (W * H * 4))); }

static double compare(const std::vector<uint8_t>& a, const std::string& tga) {
    FILE* f = fopen(tga.c_str(), "rb");
    if (!f) return 1e30;
    uint8_t head[18];
    std::vector<uint8_t> data(W * H * 4);
    size_t got = fread(head, 1, 18, f);
    uint32_t bytes = head[16] / 8;
    fseek(f, 18 + head[0], SEEK_SET);
    if (head[2] & 8) {
        // Runs of the same colour are written once.
        got = 0;
        for (int count; got < W * H && (count = fgetc(f)) != EOF;) {
            uint32_t many = uint32_t(count & 127) + 1;
            if (got + many > W * H || !fread(&data[got * bytes], bytes, count & 128 ? 1 : many, f)) break;
            for (uint32_t k = 1; k < many && (count & 128); k++) memcpy(&data[(got + k) * bytes], &data[got * bytes], bytes);
            got += many;
        }
    } else {
        got = fread(data.data(), bytes, W * H, f);
    }
    fclose(f);
    if (got != W * H || (head[12] | head[13] << 8) != int(W)) return 1e30;
    bool down = head[17] & 0x20;
    double sum = 0;
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) {
            const uint8_t *p = &data[((down ? y : H - 1 - y) * W + x) * bytes], *q = &a[(y * W + x) * 4];
            const int c[4] = {p[2], p[1], p[0], bytes == 4 ? p[3] : 255};
            for (int k = 0; k < 4; k++) sum += double(c[k] - q[k]) * (c[k] - q[k]);
        }
    return sum;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::vector<Picture> pictures;
    pictures.push_back({"landscape", paint([](float x, float y, float* c) {
        float big = soft(x / 60, y / 60), mid = soft(x / 13 + 50, y / 13), fine = soft(x / 3, y / 3 + 90);
        c[0] = 40 + big * 120 + mid * 40 + fine * 20;
        c[1] = 60 + big * 90 + mid * 50 + fine * 20;
        c[2] = 90 + (1 - big) * 100 + mid * 20 + fine * 15;
    }), {40, 37, 35}});
    pictures.push_back({"drawing", paint([](float x, float y, float* c) {
        // Flat colours with thin dark outlines, smooth at the edges.
        float r = std::hypot(std::fmod(x, 97) - 48, std::fmod(y, 83) - 41), edge = std::fabs(r - 30);
        float ink = std::fmax(0, std::fmin(1, 2.5f - edge));
        int which = int(x / 97) * 3 + int(y / 83);
        float in = std::fmax(0, std::fmin(1, 30.5f - r));
        for (int k = 0; k < 3; k++) {
            float fill = float(noise(uint32_t(which * 3 + k)) & 255), ground = 180 - 30 * float(k) + y / 10;
            c[k] = (fill * in + ground * (1 - in)) * (1 - ink) + 15 * ink;
        }
    }), {39, 36, 33}});
    pictures.push_back({"sprite", paint([](float x, float y, float* c) {
        float r = std::hypot(std::fmod(x, 120) - 60, std::fmod(y, 120) - 60);
        float shade = soft(x / 20, y / 20);
        c[0] = 200 * shade + 30;
        c[1] = 120 * shade + 60;
        c[2] = 60 + 40 * shade;
        c[3] = 255 * std::fmax(0, std::fmin(1, (50 - r) / 6));
    }), {40, 38, 36}});
    pictures.push_back({"letters", paint([](float x, float y, float* c) {
        c[0] = c[1] = c[2] = 255;
        bool on = noise(uint32_t(int(x / 5) * 31 + int(y / 7) * 1009)) & 1;
        c[3] = on ? 255 - 90 * soft(x, y) : 0;
    }), {30, 26, 23}});
    pictures.push_back({"slopes", paint([](float x, float y, float* c) {
        // Which way a surface faces: two numbers that know nothing of each other, and one of both.
        float a = soft(x / 40, y / 40) * 1.6f - 0.8f, b = soft(x / 40 + 77, y / 40 + 33) * 1.2f - 0.6f;
        c[0] = 127.5f + a * 127.5f;
        c[1] = 127.5f + b * 127.5f;
        c[2] = 127.5f + std::sqrt(std::fmax(0, 1 - a * a - b * b)) * 127.5f;
    }), {38, 35, 33}});

    int failed = 0;
    for (auto& p : pictures) {
        for (uint32_t block = 4; block <= 6; block++) {
            uint32_t columns = (W + block - 1) / block, rows = (H + block - 1) / block;
            std::vector<uint8_t> out(columns * rows * 16);
            auto start = std::chrono::steady_clock::now();
            uint64_t own = encodeAstc(p.texels.data(), W * 4, W, H, block, out.data());
            double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            double tried = tryAstc(p.texels.data(), W * 4, W, H, block, 16);
            FILE* f = fopen("test.astc", "wb");
            const uint8_t head[16] = {0x13, 0xAB, 0xA1, 0x5C, uint8_t(block), uint8_t(block), 1, W & 255, W >> 8, 0, H & 255, H >> 8, 0, 1, 0, 0};
            fwrite(head, 1, 16, f);
            fwrite(out.data(), 1, out.size(), f);
            fclose(f);
            if (system((std::string(argv[1]) + " -dl test.astc test.tga -silent").c_str())) printf("could not decode\n");
            double is = decibels(compare(p.texels, "test.tga")), said = decibels(double(own));
            bool good = std::fabs(is - said) < 0.7 && is >= p.wanted[block - 4];
            failed += !good;
            printf("%s %-9s in blocks of %u: %.1f dB, said %.1f, tried %.1f; %.1f million texels a second\n", good ? "ok    " : "FAILED", p.name, block, is, said,
                   decibels(tried * W * H * 4), W * H / seconds / 1e6);
        }
    }
    printf("%d failed\n", failed);
    return failed != 0;
}
