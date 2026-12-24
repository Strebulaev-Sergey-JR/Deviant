// The ready-made Direct3D in a folder of its own beside this one, for what this one does not do yet.
#pragma once
#include <windows.h>

namespace gd {

// Steam's own windows, which are drawn by it as before.
bool forSteam();

// A function of the ready-made [library], null when it is not there.
void* ready(const char* library, const char* function);

}  // namespace gd
