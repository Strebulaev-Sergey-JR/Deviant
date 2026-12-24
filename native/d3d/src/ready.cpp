#include "ready.h"

#include "log.h"

#include <cstdio>
#include <cstring>

namespace gd {

bool forSteam() {
    static const bool steam = [] {
        char path[MAX_PATH] = {};
        GetModuleFileNameA(nullptr, path, sizeof path - 1);
        const char* name = strrchr(path, '\\');
        name = name ? name + 1 : path;
        return !_stricmp(name, "steam.exe") || !_stricmp(name, "steamwebhelper.exe");
    }();
    return steam;
}

void* ready(const char* library, const char* function) {
    char path[MAX_PATH * 2] = {};
    UINT length = GetSystemDirectoryA(path, MAX_PATH);
    snprintf(path + length, sizeof path - length, "\\ready\\%s", library);
    HMODULE module = LoadLibraryA(path);
    void* found = module ? reinterpret_cast<void*>(GetProcAddress(module, function)) : nullptr;
    if (!found) log("no %s in %s", function, path);
    return found;
}

}  // namespace gd
