// The settings that the app can change while a game runs. It writes them down in a file, which GAMEDECK_LIVE
// names, as lines such as "fps=30", and we look at it about once a second. What the file does not say is as
// the variables said at the start.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <windows.h>

#include <atomic>
#endif

namespace gd::live {

struct Values {
    uint32_t fps = 0;   // the most frames a second, 0 for no limit
    uint32_t skip = 0;  // how many of the largest sizes of a texture are left out
    bool small = false;  // textures are kept in the smaller format
    bool shortQueue = false;
};

inline void parse(const char* text, Values& values) {
    auto of = [&](const char* name, uint32_t most, uint32_t otherwise) {
        const size_t length = strlen(name);
        for (const char* line = text; line; line = strchr(line, '\n'), line = line ? line + 1 : nullptr) {
            if (strncmp(line, name, length) || line[length] != '=') continue;
            const unsigned long value = strtoul(line + length + 1, nullptr, 10);
            return value <= most ? uint32_t(value) : otherwise;
        }
        return otherwise;
    };
    values.fps = of("fps", 1000, values.fps);
    values.skip = of("skip", 2, values.skip);
    values.small = of("small", 1, values.small);
    values.shortQueue = of("queue", 1, values.shortQueue);
}

// Keeps frames at least 1/fps seconds apart. Times are in microseconds of any clock.
class Limiter {
public:
    // For how long this frame is to be kept.
    int64_t wait(int64_t now, uint32_t fps) {
        if (!fps) return next_ = 0;
        const int64_t interval = 1'000'000 / fps;
        // Late, the next is measured from this one. Further off than one frame, the limit was another.
        if (next_ <= now || next_ - now > interval) next_ = now;
        const int64_t kept = next_ - now;
        next_ += interval;
        return kept;
    }

private:
    int64_t next_ = 0;
};

#ifdef _WIN32

inline const char* file() {
    static const struct Path {
        char text[MAX_PATH] = "";
        Path() {
            if (GetEnvironmentVariableA("GAMEDECK_LIVE", text, sizeof text) >= sizeof text) text[0] = 0;
        }
    } path;
    return path.text;
}

inline Values atStart() {
    auto variable = [](const char* name) {
        char value[8] = {};
        const DWORD length = GetEnvironmentVariableA(name, value, sizeof value);
        return length && length < sizeof value ? uint32_t(strtoul(value, nullptr, 10)) : 0;
    };
    Values values;
    const uint32_t skip = variable("GAMEDECK_TEXTURE_SKIP");
    values.skip = skip <= 2 ? skip : 0;
    values.small = variable("GAMEDECK_TEXTURE_SMALL") == 1;
    values.shortQueue = variable("GAMEDECK_SHORT_QUEUE") == 1;
    return values;
}

// What holds now. From any thread.
inline Values now() {
    static const Values start = atStart();
    static std::atomic<uint32_t> packed{start.skip << 16 | uint32_t(start.small) << 20 | uint32_t(start.shortQueue) << 21};
    static std::atomic<ULONGLONG> again{0};
    const ULONGLONG time = GetTickCount64();
    ULONGLONG due = again.load(std::memory_order_relaxed);
    if (time >= due && again.compare_exchange_strong(due, time + 1000) && file()[0]) {
        HANDLE handle = CreateFileA(file(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            char text[128] = {};
            DWORD length = 0;
            if (ReadFile(handle, text, sizeof text - 1, &length, nullptr)) {
                Values values = start;
                parse(text, values);
                packed = values.fps | values.skip << 16 | uint32_t(values.small) << 20 | uint32_t(values.shortQueue) << 21;
            }
            CloseHandle(handle);
        }
    }
    const uint32_t bits = packed.load(std::memory_order_relaxed);
    return {bits & 0xFFFF, bits >> 16 & 0xF, (bits >> 20 & 1) != 0, (bits >> 21 & 1) != 0};
}

// Tells the app, once, that it is we who draw the game: only then does what it changes arrive. Not for the
// first frames, which may be a launcher's.
inline void drawn() {
    static std::atomic<uint32_t> frames{0};
    if (frames.load(std::memory_order_relaxed) > 300 || frames++ != 300 || !file()[0]) return;
    char mark[MAX_PATH + 8];
    strcpy(mark, file());
    strcat(mark, ".drawn");
    HANDLE handle = CreateFileA(mark, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
}

#endif

}  // namespace gd::live
