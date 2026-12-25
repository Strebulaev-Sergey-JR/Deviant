#include "meter.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace gd::meter {
namespace {

// Each program has a file of its own there: "name number" pairs, times in microseconds.
const std::string& place() {
    static const std::string path = [] {
        char folder[MAX_PATH];
        const DWORD length = GetEnvironmentVariableA("GAMEDECK_PACE", folder, sizeof folder);
        if (!length || length >= sizeof folder) return std::string();
        return std::string(folder) + "\\" + std::to_string(GetCurrentProcessId());
    }();
    return path;
}

SRWLOCK lock = SRWLOCK_INIT;
LONGLONG since = 0, last = 0, longest = 0;
uint32_t frames = 0, slow = 0;

}  // namespace

bool wanted() { return !place().empty(); }

void frame(uint32_t width, uint32_t height) {
    if (!wanted()) return;
    static const LONGLONG second = [] {
        LARGE_INTEGER t;
        QueryPerformanceFrequency(&t);
        return t.QuadPart;
    }();
    AcquireSRWLockExclusive(&lock);
    const LONGLONG t = now();
    if (since) {
        frames++;
        longest = std::max(longest, t - last);
        slow += t - last > second / 20;
    } else {
        since = t;
    }
    last = t;
    static const LONGLONG every = [] {
        char value[8];
        const DWORD length = GetEnvironmentVariableA("GAMEDECK_PACE_EVERY", value, sizeof value);
        return LONGLONG(length && length < sizeof value ? std::max(std::atoi(value), 1) : 15);
    }();
    if (t - since < every * second) return ReleaseSRWLockExclusive(&lock);
    static const char* const names[PARTS] = {"behind", "held", "asked", "paced", "idle", "screen", "chip", "drawn"};
    static const char* const counted[NUMBERS] = {"submissions", "passes", "draws", "dispatches", "pipelines", "answer"};
    static const std::string program = [] {
        char path[MAX_PATH] = {};
        GetModuleFileNameA(nullptr, path, sizeof path - 1);
        std::string name = path;
        name = name.substr(name.find_last_of('\\') + 1);
        std::replace(name.begin(), name.end(), ' ', '_');
        return name;
    }();
    char text[1024];
    size_t used = size_t(std::snprintf(text, sizeof text, "program %s ", program.c_str()));
    const auto put = [&](const char* name, uint64_t number) {
        const int more = std::snprintf(text + used, sizeof text - used, "%s %llu ", name, static_cast<unsigned long long>(number));
        if (more > 0) used = std::min(used + size_t(more), sizeof text - 1);
    };
    put("time", uint64_t((t - since) * 1000000 / second));
    put("frames", frames);
    put("longest", uint64_t(longest * 1000000 / second));
    put("slow", slow);
    put("width", width);
    put("height", height);
    for (uint32_t n = 0; n < PARTS; n++) {
        const uint64_t value = parts[n].exchange(0, std::memory_order_relaxed);
        put(names[n], n == Drawn ? value / 1000 : value * 1000000 / uint64_t(second));
    }
    for (uint32_t n = 0; n < NUMBERS; n++) put(counted[n], numbers[n].exchange(0, std::memory_order_relaxed));
    since = t;
    longest = 0;
    frames = slow = 0;
    ReleaseSRWLockExclusive(&lock);
    const HANDLE file = CreateFileA(place().c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written;
    WriteFile(file, text, DWORD(used), &written, nullptr);
    CloseHandle(file);
}

}  // namespace gd::meter
