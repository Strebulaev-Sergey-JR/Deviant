// The ready-made DXGI in a folder of its own beside this one, which shows the pictures of Direct3D 12.
#pragma once
#include <windows.h>

namespace gd {

// A function of the ready-made [library], null when it is not there.
void* ready(const char* library, const char* function);

}  // namespace gd
