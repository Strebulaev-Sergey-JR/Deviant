// How long the programs of the test take on this very phone: through the translator, from code of 64 and
// of 32 bits, and compiled for the processor itself, each on a fast core and on a slow one.
// Usage: bench64.exe, with bench32.exe and bencharm.exe beside it. What it prints also goes to the file
// that GAMEDECK_TEST_FILE names, or to bench.txt beside it.
#include <windows.h>
#if defined(__i386__) || defined(__x86_64__)
#include <intrin.h>
#endif

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" uint32_t run(uint32_t which);

namespace {

constexpr uint32_t PROGRAMS = 15, ALL = PROGRAMS + 2;
const char* const NAMES[ALL] = {"hash", "sort", "primes", "calls", "machine", "pointers", "pack", "spread", "planets", "matrices", "picture", "objects", "tables", "spaces", "borders", "copy", "locks"};
#if defined(__x86_64__)
const char* const KIND = "x64";
#elif defined(__i386__)
const char* const KIND = "x86";
#else
const char* const KIND = "arm";
#endif

FILE* out;
template <typename... T> void say(const char* format, T... values) {
    for (FILE* const to : {stdout, out}) {
        if (!to) continue;
        fprintf(to, format, values...);
        fflush(to);
    }
}

double now() {
    LARGE_INTEGER time, each;
    QueryPerformanceCounter(&time);
    QueryPerformanceFrequency(&each);
    return double(time.QuadPart) * 1000 / double(each.QuadPart);
}

uint32_t work(uint32_t which) {
    if (which < PROGRAMS) return run(which);
    if (which == PROGRAMS) {
        static uint8_t from[1 << 20], to[1 << 20];
        memcpy(to, from, sizeof(to));
        return to[which];
    }
    static LONG count;
    for (int n = 0; n < 20000; n++) InterlockedIncrement(&count);
    return uint32_t(count);
}

double timeOf(uint32_t which) {
    const double start = now();
    static volatile uint32_t result;
    result = work(which);
    return now() - start;
}

void stayOn(int core) {
    SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << core);
    Sleep(1);
}

void measure(int core) {
    stayOn(core);
    double least[ALL], first = 0;
    for (uint32_t which = 0; which < ALL; which++) {
        // The first time it is translated as well, and soon after that once more as a whole.
        const double start = now(), once = timeOf(which);
        least[which] = once;
        for (int n = 0; n < 5 || (n < 200 && now() - start < 150); n++) {
            const double time = timeOf(which);
            if (time < least[which]) least[which] = time;
        }
        first += once - least[which];
    }
    say("core %d %s:", core, KIND);
    for (uint32_t which = 0; which < ALL; which++) say(" %s %.2f", NAMES[which], least[which]);
    say(", first runs %.1f ms more\n", first);
}

void startNext(const std::string& folder, const char* name, int fast, int slow) {
    const std::string file = folder + name;
    std::string line = "\"" + file + "\" " + std::to_string(fast) + " " + std::to_string(slow);
    STARTUPINFOA how = {};
    how.cb = sizeof(how);
    PROCESS_INFORMATION other = {};
    if (!CreateProcessA(file.c_str(), line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &how, &other)) {
        say("%s did not start: %lu\n", name, GetLastError());
        return;
    }
    WaitForSingleObject(other.hProcess, 120000);
    CloseHandle(other.hThread);
    CloseHandle(other.hProcess);
}

}  // namespace

int main(int count, char** arguments) {
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, sizeof(path));
    const std::string folder = std::string(path, strrchr(path, '\\') + 1);
    const char* const asked = getenv("GAMEDECK_TEST_FILE");
    const bool isFirst = count < 3;
    out = fopen(asked ? asked : (folder + "bench.txt").c_str(), isFirst ? "w" : "a");
    int fast = 0, slow = 0;
    if (isFirst) {
        // Which core is the fast one is found by trying.
        SYSTEM_INFO system;
        GetSystemInfo(&system);
        const int cores = int(system.dwNumberOfProcessors);
        double least = 1e9, most = 0;
        timeOf(3);
        for (int core = 0; core < cores; core++) {
            stayOn(core);
            double time = 1e9;
            for (int n = 0; n < 40; n++) {
                const double once = timeOf(3);
                if (once < time) time = once;
            }
            if (time < least) least = time, fast = core;
            if (time > most) most = time, slow = core;
        }
        int way = 0, lists = 0, wholes = 0;
#if defined(__i386__) || defined(__x86_64__)
        int about[4];
        __cpuid(about, 0x40000000);
        if (about[1] == 0x69766544) {
            __cpuid(about, 0x40000001);
            way = about[0], lists = about[1], wholes = about[2];
        }
#endif
        say("speed of the translator, in ms: %d cores, order of memory %x, %d modules tell where it matters, %d parts as a whole so far\n", cores, way, lists, wholes);
    } else {
        fast = atoi(arguments[1]);
        slow = atoi(arguments[2]);
    }
    measure(fast);
    if (slow != fast) measure(slow);
    if (isFirst) {
        startNext(folder, "bench32.exe", fast, slow);
        startNext(folder, "bencharm.exe", fast, slow);
        say("that was all\n");
    }
    return 0;
}
