// Runs a C# program the way a console does. Usage: clr LIBRARY_FOLDER PROGRAM.exe [arguments]
#include <cstdio>
#include <cstring>

#include "../src/marshal.h"
#include "../src/program.h"

// The distribution's library calls helpers of its own by names that stand for them.
static void* plugin(const char* name) {
    if (!strncmp(name, "System.", 7)) return const_cast<char*>("libmono-native.so");
    if (!strcmp(name, "libc")) return const_cast<char*>("libc.so.6");
    if (!strcmp(name, "libm")) return const_cast<char*>("libm.so.6");
    return nullptr;
}

int main(int count, char** all) {
    if (count < 3) {
        fprintf(stderr, "clr LIBRARY_FOLDER PROGRAM.exe [arguments]\n");
        return 2;
    }
    clr::findPlugin = plugin;
    return clr::runProgram(all[1], all[2], count - 3, all + 3);
}
