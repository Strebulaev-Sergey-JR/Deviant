// Runs a C# program the way a console does. Usage: clr LIBRARY_FOLDER PROGRAM.exe [arguments]
// or, for .NET 5 and later, as `dotnet` does: clr --dotnet DOTNET_ROOT PROGRAM.dll [arguments]
// Built for the engine of 32-bit games as well, as a program of Windows.
#include <stdlib.h>
#ifndef _WIN32
#include <signal.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <cstring>

#include "../src/check.h"
#include "../src/core.h"
#include "../src/ir.h"
#include "../src/marshal.h"
#include "../src/program.h"

#ifdef _WIN32
// The C library has the few functions that the programs ask of that of Linux.
static void* plugin(const char* name) {
    if (!strncmp(name, "libc", 4) || !strncmp(name, "libm", 4)) return const_cast<char*>("msvcrt.dll");
    return nullptr;
}
static void print(const clr::Compiler&, const clr::Code&) {}
constexpr const char* SETTINGS = "Z:/etc";
#else
constexpr const char* SETTINGS = "/etc";
// The distribution's library calls helpers of its own by names that stand for them.
static void* plugin(const char* name) {
    if (!strncmp(name, "System.", 7)) return const_cast<char*>("libmono-native.so");
    if (!strcmp(name, "libc")) return const_cast<char*>("libc.so.6");
    return nullptr;
}

// CLR_PRINT names methods whose compiled form is to be seen, as parts of their names between commas.
static void print(const clr::Compiler& compiler, const clr::Code& code) {
    const std::string name = clr::nameOf(code.method, true);
    std::string wanted = getenv("CLR_PRINT");
    for (char* part = strtok(wanted.data(), ","); part; part = strtok(nullptr, ",")) {
        if (!strstr(name.c_str(), part)) continue;
        fprintf(stderr, "==== %s\n%s", name.c_str(), compiler.print().c_str());
        char path[] = "/tmp/clr-code-XXXXXX";
        const int file = mkstemp(path);
        if (file < 0 || write(file, code.start, code.size) != ssize_t(code.size)) return;
        close(file);
        char command[200];
        snprintf(command, sizeof(command), "objdump -D -b binary -m aarch64 --adjust-vma=%p %s | tail -n +8 | cut -f1,3- >&2; rm %s", static_cast<void*>(code.start), path, path);
        if (system(command)) return;
        return;
    }
}

// What that helper library expects of the engine around it. Nothing of it is needed here: calls out
// of our compiled code are safe for the collector as they are, and keep the last error themselves.
#define EXPECTED extern "C" __attribute__((visibility("default")))
EXPECTED void mono_add_internal_call_with_flags(const char*, const void*, int) {}
EXPECTED void mono_marshal_set_last_error() {}
EXPECTED void* mono_threads_enter_gc_safe_region_internal(void*) { return nullptr; }
EXPECTED void mono_threads_exit_gc_safe_region_internal(void*, void*) {}
#endif

// Compiles all there is in some assemblies: clr --all LIBRARY_FOLDER NAME.dll...
[[maybe_unused]] static clr::Report* reported;
static int compileThem(int count, char** all) {
    // A method the compiler does not come back from has to be told by its name.
#ifndef _WIN32
    signal(SIGALRM, [](int) {
        if (reported && reported->now) fprintf(stderr, "still at %s after %u methods\n", clr::nameOf(reported->now, true).c_str(), reported->compiled);
        abort();
    });
#endif
    clr::addAllInternals();
    clr::start(all[0]);
    size_t failed = 0;
    for (int n = 1; n < count; n++) {
        std::string why;
        clr::Assembly* const assembly = clr::loadAssembly((std::string(strchr(all[n], '/') ? "" : all[0]) + (strchr(all[n], '/') ? "" : "/") + all[n]).c_str(), &why);
        if (!assembly) { printf("%s cannot be loaded: %s\n", all[n], why.c_str()); return 1; }
        clr::Report report;
        reported = &report;
#ifndef _WIN32
        alarm(150);
#endif
        const clr::u64 begun = clr::sys::ticks();
        clr::compileAll(assembly, report);
#ifndef _WIN32
        alarm(0);
#endif
        printf("%s: %u methods compiled in %.1f s, %zu not, %zu functions absent\n", all[n], report.compiled, double(clr::sys::ticks() - begun) / 1e7, report.failed.size(), report.absent.size());
        for (const std::string& one : report.failed) printf("  not compiled: %s\n", one.c_str());
        for (const std::string& one : report.absent) printf("  absent: %s\n", one.c_str());
        failed += report.failed.size();
    }
    return failed ? 1 : 0;
}

// CLR_STEPS has the garbage collected in small steps, as a player can ask for.
// CLR_TELL tells which methods are compiled while the program runs.
static void tell(const clr::Compiler&, const clr::Code& code) { fprintf(stderr, "compiled: %s\n", clr::nameOf(code.method, true).c_str()); }

int main(int count, char** all) {
    if (count == 5 && !strcmp(all[1], "--prepare")) clr::sys::endProcess(clr::prepareGame(all[2], strcmp(all[3], "-") ? all[3] : nullptr, all[4]) ? 0 : 1);
    if (count > 3 && !strcmp(all[1], "--all")) {
        const int result = compileThem(count - 2, all + 2);
        fflush(stdout);
        clr::sys::endProcess(result);       // its threads are still there
    }
    if (count < 3) {
        fprintf(stderr, "clr LIBRARY_FOLDER PROGRAM.exe [arguments]\n");
        return 2;
    }
    clr::findPlugin = plugin;
    clr::settingsFolder = SETTINGS;
    if (getenv("CLR_STEPS")) clr::setIncremental(true);
    if (getenv("CLR_PRINT")) clr::whenCompiled = print;
    if (getenv("CLR_TELL")) clr::whenCompiled = tell;
    if (count > 3 && !strcmp(all[1], "--dotnet")) {
        const std::string library = clr::core::libraryFor(all[3], all[2]);
        if (library.empty()) {
            fprintf(stderr, "no .NET for %s\n", all[3]);
            return 2;
        }
        return clr::runProgram(library.c_str(), all[3], count - 4, all + 4);
    }
    return clr::runProgram(all[1], all[2], count - 3, all + 3);
}
