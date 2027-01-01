// Compiles a game's C# code before its first start, and finds out whether our engine can run it.
// Usage: clr-prepare.exe ENGINE.dll MANAGED_FOLDER UnityPlayer.dll RESULT_FOLDER [waited]
// With "waited" somebody waits for it, and it runs on whichever cores are free.
// The result is in the folder's file "verdict", whose first line is "yes" or "no". It says no until
// everything is done. When there is none, nothing was even begun, and that is a no as well.
// It ends with 0 for a yes, 1 for a no, 2 when it was called wrongly, 3 when there is no engine,
// 4 when the game's own Mono was loaded and 100 when it took too long. A crash ends it with the low
// byte of its Windows code, 5 for a failed access.
#include <windows.h>

#include <cstdlib>
#include <string>

constexpr DWORD MOST_MINUTES = 45;

static std::string narrow(const wchar_t* text) {
    std::string out(size_t(WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr)), 0);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), int(out.size()), nullptr, nullptr);
    return out;
}

// It is in no hurry, and the fast cores are for whatever else goes on. Windows does not know which
// those are on a phone, but the system below tells how fast each one gets.
static void takeSlowCores() {
    DWORD_PTR own = 0, all = 0, slow = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &own, &all)) return;
    unsigned long least = ~0ul;
    for (int core = 0; core < int(sizeof(own) * 8); core++) {
        if (!(own >> core & 1)) continue;
        const std::wstring path = L"\\\\?\\unix\\sys\\devices\\system\\cpu\\cpu" + std::to_wstring(core) + L"\\cpufreq\\cpuinfo_max_freq";
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        char text[32] = {};
        DWORD got = 0;
        const bool good = ReadFile(file, text, sizeof(text) - 1, &got, nullptr);
        CloseHandle(file);
        const unsigned long speed = good ? strtoul(text, nullptr, 10) : 0;
        if (!speed) return;
        if (speed < least) { least = speed; slow = 0; }
        if (speed == least) slow |= DWORD_PTR(1) << core;
    }
    if (slow) SetProcessAffinityMask(GetCurrentProcess(), slow);
}

// Whatever happens, it ends by itself. The verdict says by then how far it got.
static DWORD WINAPI endInTime(void*) {
    Sleep(MOST_MINUTES * 60 * 1000);
    TerminateProcess(GetCurrentProcess(), 100);
    return 0;
}

int wmain(int count, wchar_t** all) {
    if (count != 5 && count != 6) return 2;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    if (count == 5) takeSlowCores();
    CloseHandle(CreateThread(nullptr, 0, endInTime, nullptr, 0, nullptr));
    const HMODULE engine = LoadLibraryW(all[1]);
    if (!engine) return 3;
    const auto prepare = reinterpret_cast<int (*)(const char*, const char*, const char*)>(reinterpret_cast<void*>(GetProcAddress(engine, "clr_prepare")));
    if (!prepare) return 4;                  // the game's own Mono was loaded
    const int good = prepare(narrow(all[2]).c_str(), narrow(all[3]).c_str(), narrow(all[4]).c_str());
    TerminateProcess(GetCurrentProcess(), good ? 0 : 1);
}
