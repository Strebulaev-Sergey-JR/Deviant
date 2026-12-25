// Compiles a game's C# code before its first start, and finds out whether our engine can run it.
// Usage: clr-prepare.exe ENGINE.dll MANAGED_FOLDER UnityPlayer.dll RESULT_FOLDER
// The result is in the folder's file "verdict". When there is none, something went wrong, and that
// is a no as well.
#include <windows.h>

#include <string>

static std::string narrow(const wchar_t* text) {
    std::string out(size_t(WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr)), 0);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), int(out.size()), nullptr, nullptr);
    return out;
}

int wmain(int count, wchar_t** all) {
    if (count != 5) return 2;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const HMODULE engine = LoadLibraryW(all[1]);
    if (!engine) return 3;
    const auto prepare = reinterpret_cast<int (*)(const char*, const char*, const char*)>(reinterpret_cast<void*>(GetProcAddress(engine, "clr_prepare")));
    if (!prepare) return 4;                  // the game's own Mono was loaded
    const int good = prepare(narrow(all[2]).c_str(), narrow(all[3]).c_str(), narrow(all[4]).c_str());
    TerminateProcess(GetCurrentProcess(), good ? 0 : 1);
}
