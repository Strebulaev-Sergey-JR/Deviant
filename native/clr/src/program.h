// The program as a whole: where it lies, how it begins and ends.
#pragma once
#include <string>
#include <vector>

namespace clr {

struct Assembly;
struct Array;

// Runs the Main of a program and gives its exit code.
int runProgram(const char* library, const char* path, int count, char** arguments);
void addAllInternals();
int runMain(Assembly* assembly, Array* arguments);
[[noreturn]] void endProgram();
void setCommandLine(const std::vector<std::string>& all);

extern int exitCode;
extern bool shuttingDown;
extern Assembly* entryAssembly;
const std::string& libraryFolder();
extern std::string settingsFolder;       // where the class library finds its settings, if that was told
std::string settingsPath();
const std::string& programFolder();     // with a slash at its end
const std::string& programName();
void setProgram(const std::string& folder, const std::string& name);

} // namespace clr
