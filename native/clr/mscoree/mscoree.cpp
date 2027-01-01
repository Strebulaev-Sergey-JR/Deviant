// Deviant's mscoree.dll: what Windows loads to run a program of the .NET Framework. It hands the
// program to our engine, mono-2.0-bdwgc.dll of the folder that DEVIANT_ENGINE names (the one of
// WINEDLLPATH, with a folder for each kind of PC), with the class library that DEVIANT_NET names.
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <cwchar>

namespace {

using Run = int (*)(const wchar_t* root, const wchar_t* path, int count, wchar_t** arguments);

[[noreturn]] void give(const char* why) {
    fprintf(stderr, "Deviant mscoree: %s\n", why);
    fflush(stderr);
    ExitProcess(0x80131700);   // CLR_E_SHIM_RUNTIMELOAD
}

} // namespace

extern "C" int _CorExeMain() {
    static wchar_t root[1024], path[32768];
    const DWORD length = GetEnvironmentVariableW(L"DEVIANT_NET", root, 1024);
    if (!length || length >= 1024) give("no class library is named");
    if (!GetModuleFileNameW(nullptr, path, 32768)) give("the program cannot be told");
    int count = 0;
    wchar_t** const line = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!line) give("the command line cannot be read");
    // Named by its whole path: Wine does not look for a library of its own that no folder of Windows has.
    static wchar_t library[1200];
    const DWORD own = GetEnvironmentVariableW(L"DEVIANT_ENGINE", library, 1024);
    if (!own || own >= 1024) give("no engine is named");
    wcscat(library, sizeof(void*) == 4 ? L"\\i386-windows\\mono-2.0-bdwgc.dll" : L"\\x86_64-windows\\mono-2.0-bdwgc.dll");
    const HMODULE engine = LoadLibraryW(library);
    if (!engine) give("the engine cannot be loaded");
    const auto run = reinterpret_cast<Run>(reinterpret_cast<void*>(GetProcAddress(engine, "gamedeck_run_program")));
    if (!run) give("the engine that was loaded is not ours");
    ExitProcess(run(root, path, count > 0 ? count - 1 : 0, line + 1));
}

// A library of .NET that a program of Windows loads: nothing is to be done when it comes or goes.
extern "C" BOOL _CorDllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }

extern "C" void CorExitProcess(int code) { ExitProcess(code); }

// A program of Windows that wants to host .NET in itself is told that it cannot, not left to guess.
extern "C" HRESULT CorBindToRuntimeEx(LPCWSTR, LPCWSTR, DWORD, REFCLSID, REFIID, void**) { return static_cast<HRESULT>(0x80131700); }
extern "C" HRESULT CLRCreateInstance(REFCLSID, REFIID, void**) { return static_cast<HRESULT>(0x80131700); }
