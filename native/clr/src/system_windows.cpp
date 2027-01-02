#ifdef _WIN32
#include "system.h"
#include "types.h"
#include "code.h"

#include <windows.h>
#include <winternl.h>
#include <psapi.h>

#if !CLR_X86
// Where the compiler's own glue keeps the ways into x64 code and back.
extern "C" void* __os_arm64x_dispatch_call_no_redirect;
extern "C" void* __os_arm64x_dispatch_ret;
#endif
extern "C" IMAGE_DOS_HEADER __ImageBase;
extern "C" BOOLEAN NTAPI SystemFunction036(PVOID out, ULONG size);

namespace clr::sys {

namespace {

#if CLR_X86
// A game of 32 bits has 4 GB of addresses at most, often only 2, and needs most of them itself. So
// each stretch is reserved by itself, smaller, and halved as long as there is no room for it.
struct Stretch { size_t size; const size_t least; u8* at; };
constinit Stretch codes{96u << 20, 48u << 20, nullptr}, nears{96u << 20, 32u << 20, nullptr}, heaps{768u << 20, 96u << 20, nullptr}, pools{128u << 20, 32u << 20, nullptr};
#else
constexpr size_t CODE = 112ull << 20, NEAR_SIZE = 400ull << 20, HEAP = 3000ull << 20, POOL = 512ull << 20;
u8* base;
#endif
bool (*faultHandler)(Registers&, Fault, u64);

// Fields of a thread's block that the headers do not name.
#if CLR_X86
constexpr u32 STACK_BASE = 4, STACK_LIMIT = 8, DEALLOCATION_STACK = 0xE0C, TLS_SLOTS = 0xE10;
#else
constexpr u32 STACK_BASE = 8, STACK_LIMIT = 0x10, DEALLOCATION_STACK = 0x1478, TLS_SLOTS = 0x1480, ENVIRONMENT = 0x60, EC_BITMAP = 0x368;
#endif

DWORD newSlot() {
    const DWORD slot = TlsAlloc();
    if (slot >= 64) fatal("Windows has no room for what each thread keeps");
    return slot;
}
const DWORD ownSlot = newSlot(), nativeSlot = newSlot();
void*& slot(DWORD number) { return *reinterpret_cast<void**>(reinterpret_cast<u8*>(NtCurrentTeb()) + TLS_SLOTS + number * sizeof(void*)); }

std::wstring wide(const char* text) {
    const std::u16string all = toUtf16(text);
    return std::wstring(reinterpret_cast<const wchar_t*>(all.data()), all.size());
}
std::string narrow(const wchar_t* text, size_t length) { return toUtf8(reinterpret_cast<const char16*>(text), length); }
std::string narrow(const wchar_t* text) { return narrow(text, wcslen(text)); }

#if CLR_X86
// x[0] to x[7] are eax, ecx, edx, ebx, esp, ebp, esi and edi, as the processor numbers them.
void load(Registers& to, const CONTEXT& from) {
    to = {};
    const u32 all[] = {from.Eax, from.Ecx, from.Edx, from.Ebx, from.Esp, from.Ebp, from.Esi, from.Edi};
    for (int n = 0; n < 8; n++) to.x[n] = all[n];
    to.sp = from.Esp;
    to.pc = from.Eip;
}

#else
void load(Registers& to, const ARM64EC_NT_CONTEXT& from) {
    const u64 all[] = {from.X0, from.X1, from.X2, from.X3, from.X4, from.X5, from.X6, from.X7, from.X8, from.X9, from.X10, from.X11, from.X12, 0, 0, from.X15};
    memcpy(to.x, all, sizeof(all));
    to.x[16] = u64(from.X16_0) | u64(from.X16_1) << 16 | u64(from.X16_2) << 32 | u64(from.X16_3) << 48;
    to.x[17] = u64(from.X17_0) | u64(from.X17_1) << 16 | u64(from.X17_2) << 32 | u64(from.X17_3) << 48;
    to.x[18] = 0;
    to.x[19] = from.X19; to.x[20] = from.X20; to.x[21] = from.X21; to.x[22] = from.X22;
    to.x[23] = to.x[24] = to.x[28] = 0;
    to.x[25] = from.X25; to.x[26] = from.X26; to.x[27] = from.X27;
    to.x[29] = from.Fp;
    to.x[30] = from.Lr;
    to.sp = from.Sp;
    to.pc = from.Pc;
    for (int n = 0; n < 16; n++) to.v[n] = from.V[n].Low;
}
#endif

} // namespace

struct Native {
    HANDLE thread;
    const u8* block;                         // where Windows keeps what it knows of the thread
};

#if CLR_X86
static bool reserve(Stretch& one) {
    while (!one.at) {
        one.at = static_cast<u8*>(VirtualAlloc(nullptr, one.size, MEM_RESERVE, PAGE_READWRITE));
        if (one.at) break;
        if (one.size / 2 < one.least) return false;
        one.size /= 2;
    }
    return true;
}
bool reserveAll() {
    static bool all;
    if (all) return true;
    MEMORYSTATUSEX about{};
    about.dwLength = sizeof(about);
    // A program that cannot use more than 2 GB gets half of each from the start.
    if (!heaps.at && GlobalMemoryStatusEx(&about) && about.ullTotalVirtual <= 1ull << 31) {
        for (Stretch* const one : {&heaps, &codes, &nears, &pools}) one->size = std::max(one->size / 2, one->least);
    }
    // The largest first, while there is the most room.
    all = reserve(heaps) && reserve(codes) && reserve(nears) && reserve(pools);
    return all;
}
u8* codeStart() { return codes.at; }
u8* codeEnd() { return codes.at + codes.size; }
u8* nearStart() { return nears.at; }
u8* nearEnd() { return nears.at + nears.size; }
u8* heapStart() { return heaps.at; }
u8* heapEnd() { return heaps.at + heaps.size; }
u8* moreHeap(size_t size) { return static_cast<u8*>(VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_READWRITE)); }
u8* poolStart() { return pools.at; }
u8* poolEnd() { return pools.at + pools.size; }
bool commit(u8* at, size_t size) { return VirtualAlloc(at, size, MEM_COMMIT, at >= codeStart() && at < codeEnd() ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE); }
#else
bool reserveAll() {
    if (!base) base = static_cast<u8*>(VirtualAlloc(nullptr, CODE + NEAR_SIZE + HEAP + POOL, MEM_RESERVE, PAGE_READWRITE));
    return base;
}
u8* codeStart() { return base; }
u8* codeEnd() { return base + CODE; }
u8* nearStart() { return base + CODE; }
u8* nearEnd() { return base + CODE + NEAR_SIZE; }
u8* heapStart() { return base + CODE + NEAR_SIZE; }
u8* heapEnd() { return base + CODE + NEAR_SIZE + HEAP; }
u8* moreHeap(size_t) { return nullptr; }
u8* poolStart() { return heapEnd(); }
u8* poolEnd() { return heapEnd() + POOL; }
bool commit(u8* at, size_t size) {
    if (at >= codeEnd()) return VirtualAlloc(at, size, MEM_COMMIT, PAGE_READWRITE);
    // Windows wants to be told which code is not x64 code.
    MEM_EXTENDED_PARAMETER ours{};
    ours.Type = MemExtendedParameterAttributeFlags;
    ours.ULong64 = MEM_EXTENDED_PARAMETER_EC_CODE;
    static const auto allocate = reinterpret_cast<decltype(&VirtualAlloc2)>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "VirtualAlloc2")));
    return allocate && allocate(GetCurrentProcess(), at, size, MEM_COMMIT, PAGE_EXECUTE_READWRITE, &ours, 1);
}
#endif
void giveBack(u8* at, size_t size) {
    VirtualFree(at, size, MEM_DECOMMIT);
    if (!VirtualAlloc(at, size, MEM_COMMIT, PAGE_READWRITE)) fatal("memory that was given back does not return");
}
u8* pages(size_t size) { return static_cast<u8*>(VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)); }
void freePages(u8* at, size_t) { VirtualFree(at, 0, MEM_RELEASE); }
void flushCode(const void* at, size_t size) {
#if !CLR_X86
    // Done here by the processor's own instructions, as a phone has shown that what was written is
    // otherwise not always what gets run. No line of its caches is shorter than this.
    constexpr uintptr_t LINE = 16;
    const uintptr_t from = uintptr_t(at) & ~(LINE - 1), to = uintptr_t(at) + size;
    for (uintptr_t line = from; line < to; line += LINE) __asm__ volatile("dc cvau, %0" ::"r"(line) : "memory");
    __asm__ volatile("dsb ish" ::: "memory");
    for (uintptr_t line = from; line < to; line += LINE) __asm__ volatile("ic ivau, %0" ::"r"(line) : "memory");
    __asm__ volatile("dsb ish\nisb" ::: "memory");
#endif
    // Windows is told all the same, and through it whoever translates x64 code.
    FlushInstructionCache(GetCurrentProcess(), at, size);
}

const u8* mapFile(const char* path, size_t* size) {
    const HANDLE file = CreateFileW(wide(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return nullptr;
    LARGE_INTEGER length;
    const HANDLE mapping = GetFileSizeEx(file, &length) && length.QuadPart ? CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
    CloseHandle(file);
    if (!mapping) return nullptr;
    const void* const at = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(mapping);
    if (at) *size = size_t(length.QuadPart);
    return static_cast<const u8*>(at);
}
void unmapFile(const u8* at, size_t) { UnmapViewOfFile(at); }
bool exists(const char* path) {
    const DWORD about = GetFileAttributesW(wide(path).c_str());
    return about != INVALID_FILE_ATTRIBUTES && !(about & FILE_ATTRIBUTE_DIRECTORY);
}
bool writeFile(const char* path, const void* data, size_t size) {
    const std::wstring at = wide(path), next = at + L".new";
    const HANDLE file = CreateFileW(next.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    bool good = true;
    for (DWORD done; good && size; data = static_cast<const u8*>(data) + done, size -= done) good = WriteFile(file, data, DWORD(std::min<size_t>(size, 1 << 30)), &done, nullptr) && done;
    CloseHandle(file);
    return good && MoveFileExW(next.c_str(), at.c_str(), MOVEFILE_REPLACE_EXISTING);
}
void ownModule(const u8** start, size_t* size, std::string* path) {
    *start = reinterpret_cast<const u8*>(&__ImageBase);
    *size = reinterpret_cast<const IMAGE_NT_HEADERS*>(*start + __ImageBase.e_lfanew)->OptionalHeader.SizeOfImage;
    wchar_t whole[1024];
    *path = narrow(whole, GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), whole, 1024));
}
void* ownFunction(const char* name) { return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(&__ImageBase), name)); }
void random(u8* out, size_t size) { SystemFunction036(out, ULONG(size)); }

Native* attachNative() {
    if (void* const known = slot(nativeSlot)) return static_cast<Native*>(known);
    auto* const native = new Native{nullptr, reinterpret_cast<const u8*>(NtCurrentTeb())};
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &native->thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    slot(nativeSlot) = native;
    return native;
}
void detachNative(Native* native) {
    if (slot(nativeSlot) == native) slot(nativeSlot) = nullptr;
    CloseHandle(native->thread);
    delete native;
}

struct Starting { void (*run)(void*); void* argument; };
// Windows calls these two its own way, which on x86 is not the usual one.
static DWORD WINAPI begin(void* from) {
    const Starting now = *static_cast<Starting*>(from);
    delete static_cast<Starting*>(from);
    now.run(now.argument);
    return 0;
}
static void CALLBACK nothing(ULONG_PTR) {}
bool start(void (*run)(void*), void* argument, size_t stack) {
    auto* const starting = new Starting{run, argument};
    const HANDLE thread = CreateThread(nullptr, stack < 256 << 10 ? 1 << 20 : stack, begin, starting, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!thread) { delete starting; return false; }
    CloseHandle(thread);
    return true;
}

void endThread() { ExitThread(0); }

void stackBounds(u8** low, u8** high) {
    const u8* const block = reinterpret_cast<const u8*>(NtCurrentTeb());
    *low = *reinterpret_cast<u8* const*>(block + DEALLOCATION_STACK);
    *high = *reinterpret_cast<u8* const*>(block + STACK_BASE);
}

bool suspend(Native* native, Registers* out) {
    if (SuspendThread(native->thread) == DWORD(-1)) return false;
#if CLR_X86
    CONTEXT context;
    context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (!GetThreadContext(native->thread, &context)) { ResumeThread(native->thread); return false; }
#else
    ARM64EC_NT_CONTEXT context;
    context.ContextFlags = CONTEXT_FULL;
    if (!GetThreadContext(native->thread, &context.AMD64_Context)) { ResumeThread(native->thread); return false; }
#endif
    load(*out, context);
    // While x64 code runs the processor's stack is one of the emulator, and nobody tells how deep
    // the program's own stack is. So all of it counts that was ever used.
    const u8* const high = *reinterpret_cast<u8* const*>(native->block + STACK_BASE);
    const u8* const low = *reinterpret_cast<u8* const*>(native->block + DEALLOCATION_STACK);
    const u8* const sp = reinterpret_cast<const u8*>(out->sp);
    if (sp < low || sp >= high) out->sp = *reinterpret_cast<const uptr*>(native->block + STACK_LIMIT);
    return true;
}
void resume(Native* native) { ResumeThread(native->thread); }

u64 threadId() { return GetCurrentThreadId(); }
void yield() { SwitchToThread(); }
void sleep(u32 milliseconds) { Sleep(milliseconds); }
void nameThread(const char* name) {
    static const auto set = reinterpret_cast<HRESULT (WINAPI*)(HANDLE, PCWSTR)>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "SetThreadDescription")));
    if (set) set(GetCurrentThread(), wide(name).c_str());
}
void lowerPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }
int cores() {
    SYSTEM_INFO about;
    GetSystemInfo(&about);
    return int(about.dwNumberOfProcessors);
}
Thread* current() { return static_cast<Thread*>(slot(ownSlot)); }
void setCurrent(Thread* thread) { slot(ownSlot) = thread; }

u64 mostMemory() {
    PROCESS_MEMORY_COUNTERS used{};
    return K32GetProcessMemoryInfo(GetCurrentProcess(), &used, sizeof(used)) ? used.PeakWorkingSetSize : 0;
}
u64 freeMemory() {
    MEMORYSTATUSEX about{};
    about.dwLength = sizeof(about);
    return GlobalMemoryStatusEx(&about) ? about.ullAvailPhys : 0;
}
void report(const char* line) {
    using Output = int(__cdecl*)(const char*);
    static const Output output = [] {
        std::string asked;
        return variable("CLR_REPORT", asked) ? reinterpret_cast<Output>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "__wine_dbg_output"))) : nullptr;
    }();
    if (output) output(format("gamedeck: C#: %s\n", line).c_str());
}
u64 ticks() {
    static const u64 each = [] { LARGE_INTEGER one; QueryPerformanceFrequency(&one); return u64(one.QuadPart); }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return each == 10000000 ? u64(now.QuadPart) : u64(now.QuadPart) / each * 10000000 + u64(now.QuadPart) % each * 10000000 / each;
}
u64 clock() {
    FILETIME now;
    GetSystemTimePreciseAsFileTime(&now);
    return u64(now.dwHighDateTime) << 32 | now.dwLowDateTime;
}
std::string currentLocale() {
    const auto ask = [](LCTYPE what) {
        wchar_t text[16] = {};
        GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, what, text, 16);
        return narrow(text);
    };
    return ask(LOCALE_SISO639LANGNAME) + "-" + ask(LOCALE_SISO3166CTRYNAME);
}
u32 codePage() { return GetACP(); }
i64 zoneOffset(u64 at) {
    const FILETIME when{DWORD(at), DWORD(at >> 32)};
    SYSTEMTIME utc, local;
    FILETIME back, there;
    if (!FileTimeToSystemTime(&when, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local) || !SystemTimeToFileTime(&local, &there) || !SystemTimeToFileTime(&utc, &back)) return 0;
    return i64((u64(there.dwHighDateTime) << 32 | there.dwLowDateTime) - (u64(back.dwHighDateTime) << 32 | back.dwLowDateTime));
}

// ---- Events, mutexes and semaphores

static Handle told(HANDLE handle, i32* error) {
    if (error) *error = handle ? i32(GetLastError()) : 0;
    if (error && !handle) *error = i32(GetLastError());
    return Handle(handle);
}
static std::wstring nameOf(const char16* name, int length) { return std::wstring(reinterpret_cast<const wchar_t*>(name), size_t(length)); }

Handle newEvent(bool manual, bool set, const char16* name, int length, i32* error) {
    SetLastError(0);
    return told(CreateEventW(nullptr, manual, set, name && length > 0 ? nameOf(name, length).c_str() : nullptr), error);
}
Handle newMutex(bool owned, const char16* name, int length, bool* fresh) {
    SetLastError(0);
    const HANDLE handle = CreateMutexW(nullptr, owned, name && length > 0 ? nameOf(name, length).c_str() : nullptr);
    *fresh = GetLastError() != ERROR_ALREADY_EXISTS;
    return Handle(handle);
}
Handle newSemaphore(i32 count, i32 most, const char16* name, int length, i32* error) {
    SetLastError(0);
    return told(CreateSemaphoreW(nullptr, count, most, name && length > 0 ? nameOf(name, length).c_str() : nullptr), error);
}
Handle openNamed(int kind, const char16* name, int length, u32 rights, i32* error) {
    const std::wstring called = nameOf(name, length);
    SetLastError(0);
    return told(kind == 0 ? OpenEventW(rights, FALSE, called.c_str()) : kind == 1 ? OpenMutexW(rights, FALSE, called.c_str()) : OpenSemaphoreW(rights, FALSE, called.c_str()), error);
}
bool setEvent(Handle handle) { return SetEvent(HANDLE(handle)); }
bool resetEvent(Handle handle) { return ResetEvent(HANDLE(handle)); }
bool releaseMutex(Handle handle) { return ReleaseMutex(HANDLE(handle)); }
bool releaseSemaphore(Handle handle, i32 count, i32* before) { LONG had = 0; const bool good = ReleaseSemaphore(HANDLE(handle), count, &had); if (before) *before = had; return good; }
void close(Handle handle) { CloseHandle(HANDLE(handle)); }
u32 wait(const Handle* handles, int count, bool all, i32 milliseconds) { return WaitForMultipleObjectsEx(DWORD(count), reinterpret_cast<const HANDLE*>(handles), all, DWORD(milliseconds), TRUE); }
void wake(Native* native) { QueueUserAPC(nothing, native->thread, 0); }

// ---- The rest

#if CLR_X86
static bool readWord(uptr at, uptr& value) {
    SIZE_T had = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), &value, sizeof value, &had) && had == sizeof value;
}
// Where an address is, in words: a compiled method, other code of the engine, or a module.
static std::string placeOf(uptr at) {
    if (const Code* const found = findCode(u64(at) - 1)) return format("%s+%x", nameOf(found->method, true).substr(0, 120).c_str(), u32(at - uptr(found->start)));
    if (reinterpret_cast<const u8*>(at) >= codeStart() && reinterpret_cast<const u8*>(at) < codeEnd()) return format("the engine's code+%lx", static_cast<unsigned long>(reinterpret_cast<const u8*>(at) - codeStart()));
    HMODULE module = nullptr;
    char path[MAX_PATH] = "";
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<const char*>(at), &module) || !GetModuleFileNameA(module, path, sizeof path)) return format("%lx", static_cast<unsigned long>(at));
    const char* const name = strrchr(path, '\\');
    return format("%s+%lx", name ? name + 1 : path, static_cast<unsigned long>(at - uptr(module)));
}
// A call that went where there is no code: nothing runs there to tell of, but the stack still says who
// called, and the chain of frames who called that one.
static void tellBadCall(const CONTEXT& context) {
    static std::atomic<int> told{0};
    if (told.fetch_add(1) >= 4) return;
    report(format("a fault c0000005 in compiled code or behind it: a call to %lx, eax %lx, ecx %lx", context.Eip, context.Eax, context.Ecx).c_str());
    uptr back = 0;
    if (readWord(context.Esp, back)) report(format("a fault, called from %s", placeOf(back).c_str()).c_str());
    uptr frame = context.Ebp;
    for (int n = 0; n < 12; n++) {
        uptr above = 0;
        if (!readWord(frame + 4, back) || !readWord(frame, above)) break;
        report(format("a fault, under it %s", placeOf(back).c_str()).c_str());
        if (above <= frame) break;
        frame = above;
    }
}
static LONG CALLBACK onException(EXCEPTION_POINTERS* about) {
    const DWORD code = about->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_IN_PAGE_ERROR && code != EXCEPTION_DATATYPE_MISALIGNMENT && code != EXCEPTION_ILLEGAL_INSTRUCTION) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT& context = *about->ContextRecord;
    const u8* const pc = reinterpret_cast<const u8*>(uptr(context.Eip));
    const bool compiled = pc >= codeStart() && pc < codeEnd();
    if (code == EXCEPTION_ACCESS_VIOLATION && about->ExceptionRecord->NumberParameters > 1 && about->ExceptionRecord->ExceptionInformation[0] == 8 && !compiled) tellBadCall(context);
    // All other code is x86 as well. What fails there is for the program to deal with, unless it is ours.
    const u8* const own = reinterpret_cast<const u8*>(&__ImageBase);
    if (!compiled && (pc < own || pc >= own + reinterpret_cast<const IMAGE_NT_HEADERS*>(own + __ImageBase.e_lfanew)->OptionalHeader.SizeOfImage)) return EXCEPTION_CONTINUE_SEARCH;
    if (compiled) {
        static std::atomic<int> told{0};
        if (told.fetch_add(1) < 8) report(format("a fault %lx in compiled code at %lx, %lx in: %02x %02x %02x %02x", code, context.Eip, static_cast<unsigned long>(pc - codeStart()), pc[0], pc[1], pc[2], pc[3]).c_str());
    }
    Registers registers;
    load(registers, context);
    const bool memory = code != EXCEPTION_ILLEGAL_INSTRUCTION;
    if (!faultHandler || !faultHandler(registers, memory ? Fault::Memory : Fault::Other, memory && about->ExceptionRecord->NumberParameters > 1 ? about->ExceptionRecord->ExceptionInformation[1] : 0)) return EXCEPTION_CONTINUE_SEARCH;
    context.Eax = DWORD(registers.x[0]);
    context.Ebp = DWORD(registers.x[5]);
    context.Esp = DWORD(registers.sp);
    context.Eip = DWORD(registers.pc);
    return EXCEPTION_CONTINUE_EXECUTION;
}
// 32-bit Windows finds its way by the chain of frames and of fs:[0]: there is nothing to tell it.
void describeCode(bool (*)(u64, FramedCode*)) {}
#else
static LONG CALLBACK onException(EXCEPTION_POINTERS* about) {
    const DWORD code = about->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_IN_PAGE_ERROR && code != EXCEPTION_DATATYPE_MISALIGNMENT && code != EXCEPTION_ILLEGAL_INSTRUCTION) return EXCEPTION_CONTINUE_SEARCH;
    auto& context = *reinterpret_cast<ARM64EC_NT_CONTEXT*>(about->ContextRecord);
    // What fails in x64 code is for the program to deal with, as it is used to.
    const u8* const pc = reinterpret_cast<const u8*>(context.Pc);
    // A fault in what the engine has written itself goes into the report, whoever else listens.
    if (pc >= codeStart() && pc < codeEnd()) {
        const u32* const words = reinterpret_cast<const u32*>(pc);
        static std::atomic<int> told{0};
        if (told.fetch_add(1) < 8) {
            MEMORY_BASIC_INFORMATION page{};
            VirtualQuery(pc, &page, sizeof(page));
            const auto wide = [](u64 value) { return static_cast<unsigned long long>(value); };
            report(format("a fault %lx in compiled code at %llx, %llx in: there now %08x %08x, %s, protection %lx, lr %llx, x16 %llx", code, wide(context.Pc), wide(pc - codeStart()), words[0], words[1],
                isForeign(pc) ? "taken for x64 code" : "known as ARM code", page.Protect, wide(context.Lr), wide(u64(context.X16_0) | u64(context.X16_1) << 16 | u64(context.X16_2) << 32 | u64(context.X16_3) << 48)).c_str());
        }
        // Where a good instruction was refused, the processor still held what was there before it
        // was written: it is made to look again. One that is refused over and over is a bad one.
        static thread_local const u8* last = nullptr;
        static thread_local int again = 0;
        again = pc == last ? again + 1 : 0;
        last = pc;
        if (code == EXCEPTION_ILLEGAL_INSTRUCTION && words[0] && again < 3) {
            flushCode(pc, 16);
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    if (isForeign(pc)) {
        // The first ones are told, since what comes of them is often seen somewhere else.
        static std::atomic<int> left{4};
        HMODULE module = nullptr;
        wchar_t name[MAX_PATH] = L"";
        if (left.load() > 0 && left.fetch_sub(1) > 0) {
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<const wchar_t*>(pc), &module)) GetModuleFileNameW(module, name, MAX_PATH);
            const auto wide = [](u64 value) { return static_cast<unsigned long long>(value); };
            note("x64 code failed with %lx at %llx, %llx into %s, reaching for %llx; rcx %llx, rdx %llx, r8 %llx, rsp %llx", code, wide(context.Pc), wide(context.Pc - u64(uintptr_t(module))), narrow(name).c_str(),
                wide(about->ExceptionRecord->NumberParameters > 1 ? about->ExceptionRecord->ExceptionInformation[1] : 0), wide(context.X0), wide(context.X1), wide(context.X2), wide(context.Sp));
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    Registers registers;
    load(registers, context);
    const bool memory = code != EXCEPTION_ILLEGAL_INSTRUCTION;
    if (!faultHandler || !faultHandler(registers, memory ? Fault::Memory : Fault::Other, memory && about->ExceptionRecord->NumberParameters > 1 ? about->ExceptionRecord->ExceptionInformation[1] : 0)) return EXCEPTION_CONTINUE_SEARCH;
    context.X0 = registers.x[0];
    context.Fp = registers.x[29];
    context.Lr = registers.x[30];
    context.Sp = registers.sp;
    context.Pc = registers.pc;
    return EXCEPTION_CONTINUE_EXECUTION;
}
void describeCode(bool (*find)(u64, FramedCode*)) {
    static bool (*asked)(u64, FramedCode*);
    asked = find;
    const auto describe = [](DWORD64 pc, PVOID) -> PRUNTIME_FUNCTION {
        // The way back out of a frame, as Windows writes it: the stack to register 29, that and the
        // return address from there, and then over the rest.
        struct Told { u32 start, about; u32 header; u8 back[8]; };
        static std::recursive_mutex lock;
        static std::unordered_map<u64, Told*> all;
        FramedCode code;
        if (!asked(pc, &code)) return nullptr;
        const Guard guard(lock);
        Told*& told = all[code.start];
        if (!told) {
            told = static_cast<Told*>(takeNear(sizeof(Told), 8));
            const u32 steps = code.frame / 16;
            *told = {u32(code.start - u64(uintptr_t(codeStart()))), u32(reinterpret_cast<u8*>(&told->header) - codeStart()), code.size / 4 | 2u << 27,
                {0xE1, 0x40, 0xE0, u8(steps >> 16), u8(steps >> 8), u8(steps), 0xE4, 0xE4}};
        }
        return reinterpret_cast<PRUNTIME_FUNCTION>(told);
    };
    const u64 from = u64(uintptr_t(codeStart()));
    RtlInstallFunctionTableCallback(from | 3, from, DWORD(codeEnd() - codeStart()), describe, nullptr, nullptr);
}
#endif
std::string moduleAt(u64 address) {
    HMODULE module = nullptr;
    wchar_t name[MAX_PATH] = L"";
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<const wchar_t*>(address), &module)) return "";
    GetModuleFileNameW(module, name, MAX_PATH);
    const wchar_t* const last = wcsrchr(name, L'\\');
    char offset[32];
    snprintf(offset, sizeof(offset), "+%llx", static_cast<unsigned long long>(address - u64(uintptr_t(module))));
    return "(" + narrow(last ? last + 1 : name) + offset + ")";
}

void onFault(bool (*handler)(Registers&, Fault, u64)) {
    faultHandler = handler;
    AddVectoredExceptionHandler(1, onException);
}

// The task allocator's memory is what Windows programs give each other to keep.
void* allocateNative(size_t size) { return CoTaskMemAlloc(size ? size : 1); }
void freeNative(void* at) { CoTaskMemFree(at); }
void* reallocateNative(void* at, size_t size) { return CoTaskMemRealloc(at, size ? size : 1); }
void* loadLibrary(const char* name, std::string* why) {
    if (!*name) return GetModuleHandleW(nullptr);
    const HMODULE library = LoadLibraryW(wide(name).c_str());
    if (!library && why) *why = "error " + std::to_string(GetLastError());
    return library;
}
void* findSymbol(void* library, const char* name) { return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), name)); }
i32 lastError() { return i32(GetLastError()); }
void setLastError(i32 error) { SetLastError(DWORD(error)); }
#if CLR_X86
bool isForeign(const void*) { return false; }
void* foreignCall() { return nullptr; }
void* foreignReturn() { return nullptr; }
#else
bool isForeign(const void* function) {
    const u64 page = u64(uintptr_t(function)) >> 12;
    const u8* const environment = *reinterpret_cast<u8* const*>(reinterpret_cast<const u8*>(NtCurrentTeb()) + ENVIRONMENT);
    const u64* const ours = *reinterpret_cast<const u64* const*>(environment + EC_BITMAP);
    return !(ours[page / 64] >> page % 64 & 1);
}
void* foreignCall() { return __os_arm64x_dispatch_call_no_redirect; }
void* foreignReturn() { return __os_arm64x_dispatch_ret; }
#endif

std::string osVersion() {
    RTL_OSVERSIONINFOW about{};
    about.dwOSVersionInfoSize = sizeof(about);
    static const auto ask = reinterpret_cast<LONG (WINAPI*)(RTL_OSVERSIONINFOW*)>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
    if (ask) ask(&about);
    return std::to_string(about.dwMajorVersion) + "." + std::to_string(about.dwMinorVersion) + "." + std::to_string(about.dwBuildNumber) + ".0";
}
std::string userName() {
    std::string name;
    return variable("USERNAME", name) ? name : "user";
}
std::string machineName() {
    wchar_t name[256];
    DWORD size = 256;
    return GetComputerNameW(name, &size) ? narrow(name, size) : "";
}
i32 processId() { return i32(GetCurrentProcessId()); }
void endProcess(int code) {
    TerminateProcess(GetCurrentProcess(), UINT(code));
    __builtin_unreachable();
}
bool variable(const char* name, std::string& value) {
    const std::wstring called = wide(name);
    std::vector<wchar_t> room(256);
    for (;;) {
        SetLastError(0);
        const DWORD size = GetEnvironmentVariableW(called.c_str(), room.data(), DWORD(room.size()));
        if (!size && GetLastError() == ERROR_ENVVAR_NOT_FOUND) return false;
        if (size < room.size()) { value = narrow(room.data(), size); return true; }
        room.resize(size + 1);
    }
}
void setVariable(const char* name, const char* value) { SetEnvironmentVariableW(wide(name).c_str(), value ? wide(value).c_str() : nullptr); }
std::vector<std::string> variables() {
    std::vector<std::string> all;
    wchar_t* const block = GetEnvironmentStringsW();
    // Those that begin with = are Windows' own.
    for (const wchar_t* at = block; *at; at += wcslen(at) + 1) if (const wchar_t* const end = wcschr(at, L'='); end && end != at) all.push_back(narrow(at, size_t(end - at)));
    FreeEnvironmentStringsW(block);
    return all;
}
bool isTerminal(intptr_t file) { DWORD mode; return GetConsoleMode(HANDLE(file), &mode); }
std::string folder(i32 which) {
    // The numbers of the class library are those of the shell.
    static const auto ask = reinterpret_cast<HRESULT (WINAPI*)(HWND, int, HANDLE, DWORD, LPWSTR)>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"shell32.dll"), "SHGetFolderPathW")));
    wchar_t path[MAX_PATH] = {};
    return ask && ask(nullptr, which, nullptr, 0, path) == S_OK ? narrow(path) : "";
}
std::vector<std::string> drives() {
    std::vector<std::string> all;
    const DWORD there = GetLogicalDrives();
    for (int n = 0; n < 26; n++) if (there >> n & 1) all.push_back(std::string(1, char('A' + n)) + ":\\");
    return all;
}
std::string fullPath(const char* path) {
    const std::wstring at = wide(path);
    std::vector<wchar_t> room(MAX_PATH);
    for (;;) {
        const DWORD size = GetFullPathNameW(at.c_str(), DWORD(room.size()), room.data(), nullptr);
        if (!size) return path;
        if (size < room.size()) return narrow(room.data(), size);
        room.resize(size + 1);
    }
}

} // namespace clr::sys
#endif
