#include "pool.h"

#include <utility>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace clr {

void (*noteSink)(const char* text);

void* Arena::take(size_t size, size_t align) {
    uintptr_t place = alignUp(uintptr_t(at_), align);
    if (!at_ || place + size > uintptr_t(end_)) {
        const size_t want = size + align + sizeof(Chunk);
        const size_t whole = want > PAGE ? want : PAGE;
        auto* const chunk = static_cast<Chunk*>(whole == PAGE ? takePage() : malloc(whole));
        if (!chunk) fatal("no memory left for %zu bytes", whole);
        chunk->next = chunks_;
        chunk->size = whole;
        chunks_ = chunk;
        at_ = reinterpret_cast<u8*>(chunk + 1);
        end_ = reinterpret_cast<u8*>(chunk) + whole;
        used_ += whole;
        place = alignUp(uintptr_t(at_), align);
    }
    at_ = reinterpret_cast<u8*>(place + size);
    return reinterpret_cast<void*>(place);
}

void Arena::clear() {
    while (chunks_) {
        Chunk* const next = chunks_->next;
        if (chunks_->size == PAGE) givePage(chunks_);
        else free(chunks_);
        chunks_ = next;
    }
    at_ = end_ = nullptr;
    used_ = 0;
}

u64 hashBytes(const void* data, size_t size, u64 seed) {
    const u8* p = static_cast<const u8*>(data);
    u64 hash = seed;
    for (; size >= 8; p += 8, size -= 8) {
        u64 word;
        memcpy(&word, p, 8);
        hash = (hash ^ word) * 0x9E3779B97F4A7C15ull;
        hash ^= hash >> 32;
    }
    for (; size; p++, size--) hash = (hash ^ *p) * 0x100000001B3ull;
    return hash ^ hash >> 31;
}

static std::string formatted(const char* pattern, va_list all) {
    va_list again;
    va_copy(again, all);
    const int size = vsnprintf(nullptr, 0, pattern, again);
    va_end(again);
    std::string text(size_t(size > 0 ? size : 0), 0);
    vsnprintf(text.data(), text.size() + 1, pattern, all);
    return text;
}

std::string format(const char* pattern, ...) {
    va_list all;
    va_start(all, pattern);
    std::string text = formatted(pattern, all);
    va_end(all);
    return text;
}

void note(const char* pattern, ...) {
    va_list all;
    va_start(all, pattern);
    const std::string text = formatted(pattern, all);
    va_end(all);
    if (noteSink) return noteSink(text.c_str());
    fprintf(stderr, "clr: %s\n", text.c_str());
    fflush(stderr);
}

void (*beforeEnd)();
void (*onFatal)(const char* why);
void fatal(const char* pattern, ...) {
    va_list all;
    va_start(all, pattern);
    const std::string text = formatted(pattern, all);
    va_end(all);
    if (noteSink) noteSink(text.c_str());
    fprintf(stderr, "clr: %s\n", text.c_str());
    fflush(stderr);
    if (onFatal) std::exchange(onFatal, nullptr)(text.c_str());
    if (beforeEnd) std::exchange(beforeEnd, nullptr)();
    abort();
}

std::string toUtf8(const char16* text, size_t length) {
    std::string out;
    out.reserve(length);
    for (size_t n = 0; n < length; n++) {
        u32 c = text[n];
        if (c >= 0xD800 && c < 0xDC00 && n + 1 < length && text[n + 1] >= 0xDC00 && text[n + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (text[++n] - 0xDC00);
        } else if (c >= 0xD800 && c < 0xE000) {
            c = 0xFFFD;
        }
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | c >> 6);
            out += char(0x80 | (c & 63));
        } else if (c < 0x10000) {
            out += char(0xE0 | c >> 12);
            out += char(0x80 | (c >> 6 & 63));
            out += char(0x80 | (c & 63));
        } else {
            out += char(0xF0 | c >> 18);
            out += char(0x80 | (c >> 12 & 63));
            out += char(0x80 | (c >> 6 & 63));
            out += char(0x80 | (c & 63));
        }
    }
    return out;
}

std::u16string toUtf16(std::string_view text) {
    std::u16string out;
    out.reserve(text.size());
    for (size_t n = 0; n < text.size();) {
        const u8 first = u8(text[n]);
        const int more = first < 0x80 ? 0 : first >> 5 == 6 ? 1 : first >> 4 == 14 ? 2 : first >> 3 == 30 ? 3 : -1;
        u32 c = more == 0 ? first : more == 1 ? first & 31 : more == 2 ? first & 15 : first & 7;
        bool good = more >= 0 && n + size_t(more) < text.size();
        for (int k = 1; good && k <= more; k++) {
            const u8 next = u8(text[n + size_t(k)]);
            good = next >> 6 == 2;
            c = c << 6 | (next & 63);
        }
        if (!good) {
            out += char16(0xFFFD);
            n++;
            continue;
        }
        n += size_t(more) + 1;
        if (c >= 0x10000) {
            out += char16(0xD800 + ((c - 0x10000) >> 10));
            out += char16(0xDC00 + ((c - 0x10000) & 0x3FF));
        } else {
            out += char16(c);
        }
    }
    return out;
}

} // namespace clr
