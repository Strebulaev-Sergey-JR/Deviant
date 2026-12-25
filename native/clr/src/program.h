#pragma once

namespace clr {

// Runs the Main of a program and gives its exit code.
int runProgram(const char* library, const char* path, int count, char** arguments);
extern int exitCode;

} // namespace clr
