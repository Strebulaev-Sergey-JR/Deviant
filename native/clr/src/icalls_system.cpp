// What System.dll and System.Core.dll ask for themselves. Sockets, starting programs and counters
// of performance are not here: a game that needs them is told so before it starts.
#include "files.h"
#include "icalls.h"
#include "program.h"

namespace clr {

const void* unityTls;

namespace {

namespace files = sys::files;

const Internal all[] = {
    INTERNAL("Mono.Unity.UnityTls::GetUnityTlsInterface", () -> const void* { return unityTls; }),
    INTERNAL("System.Configuration.DefaultConfig::get_machine_config_path", () -> Object* { return newString(settingsPath()); }),
    INTERNAL("System.Configuration.DefaultConfig::get_bundled_machine_config", () -> Object* { return nullptr; }),
    INTERNAL("System.Configuration.InternalConfigurationHost::get_bundled_machine_config", () -> Object* { return nullptr; }),
    INTERNAL("System.Configuration.InternalConfigurationHost::get_bundled_app_config", () -> Object* { return nullptr; }),
    INTERNAL("System.Diagnostics.DefaultTraceListener::WriteWindowsDebugString", (const char16* text) -> void { size_t n = 0; while (text[n]) n++; note("%s", toUtf8(text, n).c_str()); }),
    INTERNAL("System.Diagnostics.DefaultTraceListener::WriteWindowsDebugString(string)", (String* said) -> void { if (said) note("%s", text(said).c_str()); }),
    INTERNAL("System.Diagnostics.Assert::ShowDefaultAssertDialog", (String* condition, String* message, String*, String*) -> i32 { note("an assertion failed: %s %s", condition ? text(condition).c_str() : "", message ? text(message).c_str() : ""); return 2; }),
    // 1: the library looks for changes itself from time to time.
    INTERNAL("System.IO.FileSystemWatcher::InternalSupportsFSW", () -> i32 { return 1; }),
    INTERNAL("Mono.Net.Security.MonoTlsProviderFactory::IsBtlsSupported", () -> bool { return false; }),

    INTERNAL("System.IO.MemoryMappedFiles.MemoryMapImpl::OpenFileInternal", (const char16* path, i32, i32 mode, const char16* name, i32, i64* capacity, i32 access, i32, i32* error) -> files::Mapping* { return files::openMapping(path, mode, name, capacity, access, error); }),
    INTERNAL("System.IO.MemoryMappedFiles.MemoryMapImpl::OpenHandleInternal", (sys::Handle file, const char16*, i32, i64* capacity, i32 access, i32, i32* error) -> files::Mapping* { return files::openMapping(file, capacity, access, error); }),
    INTERNAL("System.IO.MemoryMappedFiles.MemoryMapImpl::CloseMapping", (files::Mapping* mapping) -> void { files::closeMapping(mapping); }),
    INTERNAL("System.IO.MemoryMappedFiles.MemoryMapImpl::Flush", (files::View* view) -> void { files::flushView(view); }),
    INTERNAL("System.IO.MemoryMappedFiles.MemoryMapImpl::ConfigureHandleInheritability", (files::Mapping*, i32) -> void {}),
    INTERNAL("System.IO.MemoryMappedFiles.MemoryMapImpl::Unmap", (files::View* view) -> bool { return files::closeView(view); }),
    INTERNAL("System.IO.MemoryMappedFiles.MemoryMapImpl::MapInternal", (files::Mapping* mapping, i64 offset, i64* size, i32 access, files::View** view, void** at) -> i32 { return files::openView(mapping, offset, size, access, view, at); }),
};

} // namespace

void addSystemInternals() { addInternals(all, std::size(all)); }

} // namespace clr
