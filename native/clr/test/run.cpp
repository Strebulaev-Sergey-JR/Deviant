// Runs a C# program the way a console does. Usage: clr LIBRARY_FOLDER PROGRAM.exe [arguments]
#include <cstdio>

#include "../src/program.h"

int main(int count, char** all) {
    if (count < 3) {
        fprintf(stderr, "clr LIBRARY_FOLDER PROGRAM.exe [arguments]\n");
        return 2;
    }
    return clr::runProgram(all[1], all[2], count - 3, all + 3);
}
