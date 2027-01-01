#ifdef _WIN32
// Other programs, as the class library asks for them. Only games on Windows get here: on the system
// the tests run on, the check says that these functions are absent.
#include "icalls.h"

#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#include <tlhelp32.h>

namespace clr {

namespace {

// Few games ask, so what this needs of Windows is not loaded with the engine.
template <class F> F* lent(const wchar_t* library, const char* name) {
    HMODULE const from = LoadLibraryW(library);
    return from ? reinterpret_cast<F*>(reinterpret_cast<void*>(GetProcAddress(from, name))) : nullptr;
}
#define LENT(library, name) static const auto name##_ = lent<decltype(name)>(L##library, #name)

struct Handles {
    HANDLE handle;
    explicit Handles(HANDLE of) : handle(of) {}
    ~Handles() { if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    explicit operator bool() const { return handle && handle != INVALID_HANDLE_VALUE; }
};
HANDLE of(iptr handle) { return reinterpret_cast<HANDLE>(handle); }
wchar_t* wide(std::u16string& text) { return reinterpret_cast<wchar_t*>(text.data()); }
const wchar_t* wide(const char16* text) { return reinterpret_cast<const wchar_t*>(text); }
String* made(const wchar_t* text, size_t length) { return newString(reinterpret_cast<const char16*>(text), length); }
std::u16string textOf(const String* from) { return from ? std::u16string(from->chars, size_t(from->length)) : std::u16string(); }
template <class T> void set(Object* to, const char* name, const T& value) { to->at<T>(fieldOf(to->cls(), name)->offset) = value; }
void set(Object* to, const char* name, Object* value) { store(&to->at<Object*>(fieldOf(to->cls(), name)->offset), value); }

// ---- What a file tells about itself

void describeFile(Object* to, const wchar_t* path) {
    LENT("version.dll", GetFileVersionInfoSizeW);
    LENT("version.dll", GetFileVersionInfoW);
    LENT("version.dll", VerQueryValueW);
    LENT("version.dll", VerLanguageNameW);
    if (!GetFileVersionInfoSizeW_ || !GetFileVersionInfoW_ || !VerQueryValueW_ || !VerLanguageNameW_) return;
    DWORD none = 0;
    std::vector<u8> all(GetFileVersionInfoSizeW_(path, &none));
    if (all.empty() || !GetFileVersionInfoW_(path, 0, DWORD(all.size()), all.data())) return;
    const VS_FIXEDFILEINFO* fixed = nullptr;
    UINT size = 0;
    if (VerQueryValueW_(all.data(), L"\\", const_cast<void**>(reinterpret_cast<const void**>(&fixed)), &size)) {
        const std::pair<const char*, DWORD> numbers[] = {
            {"filemajorpart", fixed->dwFileVersionMS >> 16}, {"fileminorpart", fixed->dwFileVersionMS & 0xFFFF},
            {"filebuildpart", fixed->dwFileVersionLS >> 16}, {"fileprivatepart", fixed->dwFileVersionLS & 0xFFFF},
            {"productmajorpart", fixed->dwProductVersionMS >> 16}, {"productminorpart", fixed->dwProductVersionMS & 0xFFFF},
            {"productbuildpart", fixed->dwProductVersionLS >> 16}, {"productprivatepart", fixed->dwProductVersionLS & 0xFFFF},
        };
        for (const auto& [name, value] : numbers) set(to, name, i32(value));
        const DWORD flags = fixed->dwFileFlags & fixed->dwFileFlagsMask;
        const std::pair<const char*, DWORD> marks[] = {{"isdebug", VS_FF_DEBUG}, {"isprerelease", VS_FF_PRERELEASE}, {"ispatched", VS_FF_PATCHED}, {"isprivatebuild", VS_FF_PRIVATEBUILD}, {"isspecialbuild", VS_FF_SPECIALBUILD}};
        for (const auto& [name, mark] : marks) set(to, name, u8((flags & mark) != 0));
    }
    const u16* languages = nullptr;
    const bool tells = VerQueryValueW_(all.data(), L"\\VarFileInfo\\Translation", const_cast<void**>(reinterpret_cast<const void**>(&languages)), &size) && size >= 4;
    wchar_t text[128];
    if (const DWORD length = VerLanguageNameW_(tells ? languages[0] : 0x0409, text, 128)) set(to, "language", static_cast<Object*>(made(text, std::min<size_t>(length, 127))));
    constexpr const char* NAMES[] = {"Comments", "CompanyName", "FileDescription", "FileVersion", "InternalName", "LegalCopyright", "LegalTrademarks", "OriginalFilename", "PrivateBuild", "ProductName", "ProductVersion", "SpecialBuild"};
    for (const char* const name : NAMES) {
        const wchar_t* found = nullptr;
        // Its texts are looked for in UTF-16, which is how nearly all have them.
        std::u16string key = toUtf16(format("\\StringFileInfo\\%04X04B0\\%s", tells ? languages[0] : 0x0409, name));
        if (!VerQueryValueW_(all.data(), wide(key), const_cast<void**>(reinterpret_cast<const void**>(&found)), &size)) size = 0;
        std::string field;
        for (const char* at = name; *at; at++) field += char(tolower(*at));
        set(to, field.c_str(), static_cast<Object*>(made(found, size ? wcsnlen(found, size) : 0)));
    }
}

// ---- What runs, and what it consists of

Class* diagnostics(const char* name) {
    Assembly* const system = loadedAssembly("System");
    Class* const cls = system ? findClass(system->image, "System.Diagnostics", name) : nullptr;
    if (!cls) raise("TypeLoadException", name);
    return cls;
}

Array* modulesOf(HANDLE process) {
    std::vector<HMODULE> modules(1024);
    DWORD needed = 0;
    if (!EnumProcessModules(process, modules.data(), DWORD(modules.size() * sizeof(HMODULE)), &needed)) needed = 0;
    modules.resize(std::min<size_t>(modules.size(), needed / sizeof(HMODULE)));
    Class* const cls = diagnostics("ProcessModule");
    Class* const about = diagnostics("FileVersionInfo");
    Array* const all = newArray(cls, modules.size());
    for (size_t n = 0; n < modules.size(); n++) {
        wchar_t path[1024], name[256];
        const DWORD pathSize = GetModuleFileNameExW(process, modules[n], path, 1024), nameSize = GetModuleBaseNameW(process, modules[n], name, 256);
        Object* const one = newObject(cls);
        store(&all->items<Object*>()[n], one);
        Object* const version = newObject(about);
        set(one, "version_info", version);
        describeFile(version, path);
        set(version, "filename", static_cast<Object*>(made(path, pathSize)));
        set(one, "filename", static_cast<Object*>(made(path, pathSize)));
        set(one, "modulename", static_cast<Object*>(made(name, nameSize)));
        MODULEINFO info{};
        if (GetModuleInformation(process, modules[n], &info, sizeof(info))) {
            set(one, "baseaddr", info.lpBaseOfDll);
            set(one, "entryaddr", info.EntryPoint);
            set(one, "memory_size", i32(info.SizeOfImage));
        }
    }
    return all;
}
Object* nameOfProcess(HANDLE process) {
    HMODULE first = nullptr;
    DWORD needed = 0;
    wchar_t name[256];
    if (!EnumProcessModules(process, &first, sizeof(first), &needed)) return nullptr;
    const DWORD size = GetModuleBaseNameW(process, first, name, 256);
    return size ? made(name, size) : nullptr;
}
Array* allProcesses() {
    std::vector<DWORD> all(512);
    DWORD needed = 0;
    for (;;) {
        const DWORD room = DWORD(all.size() * sizeof(DWORD));
        if (!EnumProcesses(all.data(), room, &needed)) return nullptr;
        if (needed < room) break;
        all.resize(all.size() * 2);
    }
    Array* const made = newArray(known.i4, needed / sizeof(DWORD));
    memcpy(made->data, all.data(), needed);
    return made;
}

struct Snapshot { DWORD threads = 0, parent = 0; bool found = false; };
Snapshot snapshotOf(DWORD id) {
    Snapshot out;
    const Handles all(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W one{};
    one.dwSize = sizeof(one);
    if (!all) return out;
    for (BOOL more = Process32FirstW(all.handle, &one); more; more = Process32NextW(all.handle, &one)) if (one.th32ProcessID == id) out = {one.cntThreads, one.th32ParentProcessID, true};
    return out;
}
i64 dataOf(i32 id, i32 kind, i32* error) {
    enum { THREADS, USER, SYSTEM, TOTAL, WORKING, WORKING_MOST, PRIVATE, VIRTUAL, VIRTUAL_MOST, FAULTS, ELAPSED, PARENT, PAGED };
    constexpr i32 NOT_FOUND = 1, OTHER = 2;
    *error = 0;
    if (kind == THREADS || kind == PARENT) {
        const Snapshot found = snapshotOf(DWORD(id));
        if (!found.found) *error = NOT_FOUND;
        return kind == THREADS ? found.threads : found.parent;
    }
    const Handles process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, DWORD(id)));
    if (!process) { *error = NOT_FOUND; return 0; }
    if (kind == USER || kind == SYSTEM || kind == TOTAL || kind == ELAPSED) {
        i64 begun = 0, ended = 0, system = 0, user = 0, now = 0;
        const auto time = [](i64& value) { return reinterpret_cast<FILETIME*>(&value); };
        if (!GetProcessTimes(process.handle, time(begun), time(ended), time(system), time(user))) { *error = OTHER; return 0; }
        GetSystemTimeAsFileTime(time(now));
        return (kind == USER ? user : kind == SYSTEM ? system : kind == TOTAL ? user + system : now - begun) / 10000;
    }
    PROCESS_MEMORY_COUNTERS_EX memory{};
    if (!GetProcessMemoryInfo(process.handle, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) { *error = OTHER; return 0; }
    switch (kind) {
        case WORKING: return i64(memory.WorkingSetSize);
        case WORKING_MOST: return i64(memory.PeakWorkingSetSize);
        case PRIVATE: return i64(memory.PrivateUsage);
        case VIRTUAL: case PAGED: return i64(memory.PagefileUsage);
        case VIRTUAL_MOST: return i64(memory.PeakPagefileUsage);
        case FAULTS: return memory.PageFaultCount;
        default: *error = OTHER; return 0;
    }
}

struct Search {
    DWORD id;
    HWND found;
    decltype(GetWindowThreadProcessId)* processOf;
    decltype(GetWindow)* related;
    decltype(IsWindowVisible)* visible;
};
BOOL CALLBACK look(HWND window, LPARAM given) {
    auto* const wanted = reinterpret_cast<Search*>(given);
    DWORD owner = 0;
    wanted->processOf(window, &owner);
    if (owner != wanted->id || wanted->related(window, GW_OWNER) || !wanted->visible(window)) return TRUE;
    wanted->found = window;
    return FALSE;
}
HWND mainWindowOf(DWORD id) {
    LENT("user32.dll", EnumWindows);
    static const auto processOf = lent<decltype(GetWindowThreadProcessId)>(L"user32.dll", "GetWindowThreadProcessId");
    static const auto related = lent<decltype(GetWindow)>(L"user32.dll", "GetWindow");
    static const auto visible = lent<decltype(IsWindowVisible)>(L"user32.dll", "IsWindowVisible");
    if (!EnumWindows_ || !processOf || !related || !visible) return nullptr;
    Search search{id, nullptr, processOf, related, visible};
    EnumWindows_(look, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

// ---- Starting one

struct Started {                                       // the class library's ProcInfo
    iptr process;
    i32 id;                                            // or the error, below zero
    Array* variables;
    String *user, *domain;
    wchar_t* password;
    bool loadProfile;
};

std::u16string wordOf(Object* wanted, const char* field) { return textOf(get<String*>(wanted, fieldOf(wanted->cls(), field))); }

bool startWith(Object* wanted, iptr in, iptr out, iptr errors, Started* started) {
    std::u16string path = wordOf(wanted, "fileName"), folder = wordOf(wanted, "directory"), user = textOf(started->user), domain = textOf(started->domain);
    if (path.size() > 1 && path.front() == u'"' && path.back() == u'"') path = path.substr(1, path.size() - 2);
    std::u16string line = u"\"" + path + u"\"";
    if (const std::u16string more = wordOf(wanted, "arguments"); !more.empty()) line += u" " + more;
    std::u16string variables;
    if (Array* const all = started->variables) {
        for (u64 n = 0; n < all->length; n++) if (const String* const one = all->items<String*>()[n]) { variables += textOf(one); variables += u'\0'; }
        if (variables.empty()) variables += u'\0';
        variables += u'\0';
    }
    STARTUPINFOW with{};
    with.cb = sizeof(with);
    with.dwFlags = STARTF_USESTDHANDLES;
    with.hStdInput = of(in);
    with.hStdOutput = of(out);
    with.hStdError = of(errors);
    PROCESS_INFORMATION made{};
    const DWORD flags = CREATE_UNICODE_ENVIRONMENT | (get<u8>(wanted, fieldOf(wanted->cls(), "createNoWindow")) ? CREATE_NO_WINDOW : 0);
    void* const environment = variables.empty() ? nullptr : variables.data();
    const wchar_t* const where = folder.empty() ? nullptr : wide(folder);
    BOOL good;
    if (user.empty()) {
        good = CreateProcessW(nullptr, wide(line), nullptr, nullptr, TRUE, flags, environment, where, &with, &made);
    } else {
        LENT("advapi32.dll", CreateProcessWithLogonW);
        good = CreateProcessWithLogonW_ && CreateProcessWithLogonW_(wide(user), domain.empty() ? nullptr : wide(domain), started->password, started->loadProfile ? LOGON_WITH_PROFILE : 0, nullptr, wide(line), flags, environment, where, &with, &made);
    }
    if (!good) { started->id = -i32(GetLastError()); return false; }
    CloseHandle(made.hThread);
    started->process = reinterpret_cast<iptr>(made.hProcess);
    started->id = i32(made.dwProcessId);
    return true;
}
bool open(Object* wanted, Started* started) {
    std::u16string path = wordOf(wanted, "fileName"), arguments = wordOf(wanted, "arguments"), folder = wordOf(wanted, "directory"), verb = wordOf(wanted, "verb");
    LENT("shell32.dll", ShellExecuteExW);
    if (!ShellExecuteExW_) { started->id = -ERROR_NOT_SUPPORTED; return false; }
    SHELLEXECUTEINFOW with{};
    with.cbSize = sizeof(with);
    with.fMask = SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS | SEE_MASK_UNICODE;
    // Two of the class library's numbers for how a window is shown are the other way round.
    const i32 style = get<i32>(wanted, fieldOf(wanted->cls(), "windowStyle"));
    with.nShow = style == 0 ? SW_SHOWNORMAL : style == 1 ? SW_HIDE : style;
    with.lpFile = wide(path);
    with.lpParameters = wide(arguments);
    if (!verb.empty()) with.lpVerb = wide(verb);
    if (!folder.empty()) with.lpDirectory = wide(folder);
    if (get<u8>(wanted, fieldOf(wanted->cls(), "errorDialog"))) with.hwnd = get<HWND>(wanted, fieldOf(wanted->cls(), "errorDialogParentHandle"));
    else with.fMask |= SEE_MASK_FLAG_NO_UI;
    if (!ShellExecuteExW_(&with)) { started->id = -i32(GetLastError()); return false; }
    started->process = reinterpret_cast<iptr>(with.hProcess);
    started->id = with.hProcess ? i32(GetProcessId(with.hProcess)) : 0;
    return true;
}

const Internal internals[] = {
    INTERNAL("System.Diagnostics.Process::GetProcess_internal", (i32 id) -> iptr { return reinterpret_cast<iptr>(OpenProcess(PROCESS_ALL_ACCESS, TRUE, DWORD(id))); }),
    INTERNAL("System.Diagnostics.Process::GetProcesses_internal", () -> Array* { return allProcesses(); }),
    INTERNAL("System.Diagnostics.Process::ProcessName_icall", (iptr process) -> Object* { return nameOfProcess(of(process)); }),
    INTERNAL("System.Diagnostics.Process::GetModules_icall", (Object*, iptr process) -> Array* { return modulesOf(of(process)); }),
    INTERNAL("System.Diagnostics.Process::ProcessName_internal", (iptr process) -> Object* { return nameOfProcess(of(process)); }),
    INTERNAL("System.Diagnostics.Process::GetModules_internal", (Object*, iptr process) -> Array* { return modulesOf(of(process)); }),
    INTERNAL("System.Diagnostics.FileVersionInfo::GetVersionInfo_internal", (Object* self, String* path) -> void {
        describeFile(self, wide(path->chars));
        set(self, "filename", static_cast<Object*>(path));
    }),
    INTERNAL("System.Diagnostics.Process::GetProcessData", (i32 id, i32 kind, i32* error) -> i64 { return dataOf(id, kind, error); }),
    INTERNAL("System.Diagnostics.Process::MainWindowHandle_icall", (i32 id) -> iptr { return reinterpret_cast<iptr>(mainWindowOf(DWORD(id))); }),
    INTERNAL("System.Diagnostics.Process::CreateProcess_internal", (Object* wanted, iptr in, iptr out, iptr errors, Started* started) -> bool { return startWith(wanted, in, out, errors, started); }),
    INTERNAL("System.Diagnostics.Process::ShellExecuteEx_internal", (Object* wanted, Started* started) -> bool { return open(wanted, started); }),
    INTERNAL("System.Diagnostics.FileVersionInfo::GetVersionInfo_icall", (Object* self, const char16* path, i32 length) -> void {
        describeFile(self, wide(path));
        set(self, "filename", static_cast<Object*>(newString(path, size_t(length))));
    }),
    INTERNAL("Microsoft.Win32.NativeMethods::GetCurrentProcess", () -> iptr { return reinterpret_cast<iptr>(GetCurrentProcess()); }),
    INTERNAL("Microsoft.Win32.NativeMethods::CloseProcess", (iptr process) -> bool { return CloseHandle(of(process)); }),
    INTERNAL("Microsoft.Win32.NativeMethods::TerminateProcess", (iptr process, i32 code) -> bool { return TerminateProcess(of(process), UINT(code)); }),
    INTERNAL("Microsoft.Win32.NativeMethods::GetExitCodeProcess", (iptr process, i32* code) -> bool { return GetExitCodeProcess(of(process), reinterpret_cast<DWORD*>(code)); }),
    INTERNAL("Microsoft.Win32.NativeMethods::GetPriorityClass", (iptr process) -> i32 { return i32(GetPriorityClass(of(process))); }),
    INTERNAL("Microsoft.Win32.NativeMethods::SetPriorityClass", (iptr process, i32 priority) -> bool { return SetPriorityClass(of(process), DWORD(priority)); }),
    INTERNAL("Microsoft.Win32.NativeMethods::GetProcessWorkingSetSize", (iptr process, uptr* least, uptr* most) -> bool { return GetProcessWorkingSetSize(of(process), reinterpret_cast<SIZE_T*>(least), reinterpret_cast<SIZE_T*>(most)); }),
    INTERNAL("Microsoft.Win32.NativeMethods::SetProcessWorkingSetSize", (iptr process, uptr least, uptr most) -> bool { return SetProcessWorkingSetSize(of(process), least, most); }),
    INTERNAL("Microsoft.Win32.NativeMethods::GetProcessTimes", (iptr process, i64* begun, i64* ended, i64* system, i64* user) -> bool {
        const auto time = [](i64* value) { return reinterpret_cast<FILETIME*>(value); };
        return GetProcessTimes(of(process), time(begun), time(ended), time(system), time(user));
    }),
    INTERNAL("Microsoft.Win32.NativeMethods::WaitForInputIdle", (iptr process, i32 milliseconds) -> i32 {
        LENT("user32.dll", WaitForInputIdle);
        return WaitForInputIdle_ ? i32(WaitForInputIdle_(of(process), DWORD(milliseconds))) : -1;
    }),
};

} // namespace

void addProcessInternals() { addInternals(internals, std::size(internals)); }

} // namespace clr
#endif
