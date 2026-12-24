#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>

namespace gd {
namespace {

void write(const char* format, va_list args) {
    char line[1024] = "gamedeck: ";
    int used = 10 + vsnprintf(line + 10, sizeof line - 12, format, args);
    if (used > int(sizeof line) - 2) used = sizeof line - 2;
    line[used++] = '\n';
    // A game with a window has no error stream; Wine's own log takes lines from anywhere.
    using Output = int(__cdecl*)(const char*);
    static auto output = reinterpret_cast<Output>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "__wine_dbg_output")));
    if (output) {
        line[used] = 0;
        output(line);
        return;
    }
    DWORD written;
    HANDLE out = GetStdHandle(STD_ERROR_HANDLE);
    if (out && out != INVALID_HANDLE_VALUE) WriteFile(out, line, DWORD(used), &written, nullptr);
}

}  // namespace

void log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    write(format, args);
    va_end(args);
}

void logSome(int& said, const char* format, ...) {
    if (said >= 4) return;
    said++;
    va_list args;
    va_start(args, format);
    write(format, args);
    va_end(args);
}

}  // namespace gd
