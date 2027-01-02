#include "program.h"

#include <cstdio>
#include <cstdlib>

#include "core.h"
#include "icalls.h"
#include "store.h"
#include "threads.h"
#include "emitted.h"
#include "written.h"
#include "standin.h"
#include "varargs.h"

namespace clr {

bool shuttingDown;
Assembly* entryAssembly;
int exitCode;

namespace {
std::string folder, name;
}
std::string settingsFolder;
std::string settingsPath() { return (settingsFolder.empty() ? libraryFolder() + "/../etc" : settingsFolder) + "/mono/4.5/machine.config"; }
const std::string& libraryFolder() { return searchFolders.empty() ? folder : searchFolders[0]; }
const std::string& programFolder() { return folder; }
const std::string& programName() { return name; }
void setProgram(const std::string& at, const std::string& called) { folder = at; name = called; }

void addAllInternals() {
    addCoreInternals();
    addThreadInternals();
    addMarshalInternals();
    addReflectionInternals();
    addCultureInternals();
    addUnicodeInternals();
    addNetInternals();
    if constexpr (sys::WINDOWS) addProcessInternals();
    addFileInternals();
    addSystemInternals();
    addOlderInternals();
    addMono2Internals();     // last: some are other names for those above
    addWrittenInternals();
    addEmittedInternals();
    addStandInInternals();
    addVariableInternals();
}

int runMain(Assembly* assembly, Array* arguments) {
    Image* const image = assembly->image;
    Method* const main = methodFromToken(image, image->entryPoint(), {});
    if (!main) raiseMissing();
    if (!arguments) arguments = newArray(known.string, 0);
    void* given[] = {arguments};
    Object* const result = invoke(main, nullptr, main->signature()->params.count ? given : nullptr, nullptr);
    return result && result->cls() == known.i4 ? *static_cast<i32*>(result->value()) : exitCode;
}

void endProgram() {
    static std::atomic<bool> begun{false};
    if (begun.exchange(true)) for (;;) sys::sleep(1000);
    // Those who asked for it are told, unless they fail to listen.
    if (known.core) core::ending();
    else tellDomain("ProcessExit", nullptr);
    shuttingDown = true;
    fflush(stdout);
    fflush(stderr);
    endAtOnce(exitCode);
}

int runProgram(const char* library, const char* path, int count, char** arguments) {
    const std::string whole = sys::fullPath(path);
    const size_t slash = whole.find_last_of("/\\");
    setProgram(whole.substr(0, slash + 1), whole.substr(slash + 1));
    std::vector<std::string> line{whole};
    for (int n = 0; n < count; n++) line.push_back(arguments[n]);
    setCommandLine(line);
    addAllInternals();
    openStore();
    start(library);
    if (!known.core) hearOfAssemblies();
    else core::started();
    std::string why;
    entryAssembly = loadAssembly(whole.c_str(), &why);
    if (!entryAssembly) fatal("%s cannot be run: %s", path, why.c_str());
    Array* const all = newArray(known.string, size_t(count));
    for (int n = 0; n < count; n++) store(&all->items<Object*>()[n], static_cast<Object*>(newString(arguments[n])));
    // Environment.GetCommandLineArgs of .NET reads what the host has put there.
    if (known.core) if (Class* const environment = findKnown("System", "Environment")) if (Field* const field = findField(environment, "s_commandLineArgs"); field && needLayout(environment)) {
        Array* const own = newArray(known.string, line.size());
        for (size_t n = 0; n < line.size(); n++) store(&own->items<Object*>()[n], static_cast<Object*>(newString(line[n])));
        store(reinterpret_cast<Object**>(staticsOf(environment) + field->offset), static_cast<Object*>(own));
    }
    Object* thrown = nullptr;
    static Method* const main = methodFromToken(entryAssembly->image, entryAssembly->image->entryPoint(), {});
    if (!main) fatal("%s has no beginning: %s", path, missing());
    void* given[] = {all};
    Object* const result = invoke(main, nullptr, main->signature()->params.count ? given : nullptr, &thrown);
    if (thrown) {
        unhandled(thrown);
        exitCode = !known.core ? 1 : sys::WINDOWS ? int(0xE0434352u) : 134;
        endProgram();
    }
    if (result && result->cls() == known.i4) exitCode = *static_cast<i32*>(result->value());
    // A void Main leaves what Environment.ExitCode was set to.
    else if (known.core) if (Class* const environment = findKnown("System", "Environment")) if (Method* const get = findMethod(environment, "get_ExitCode", 0, false)) {
        Object* const said = invoke(get, nullptr, nullptr, nullptr);
        if (said) exitCode = *static_cast<i32*>(said->value());
    }
    waitForForeground();
    endProgram();
}

} // namespace clr
