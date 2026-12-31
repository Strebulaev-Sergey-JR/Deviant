// What the translator needs of the system, asked of the lowest library of Windows alone.
#include "../system.h"

#include <cstring>
#include <new>

#include "nt.h"

extern "C" {
NTSYSAPI double __cdecl sin(double);
NTSYSAPI double __cdecl cos(double);
NTSYSAPI double __cdecl tan(double);
NTSYSAPI double __cdecl atan2(double, double);
NTSYSAPI double __cdecl log(double);
NTSYSAPI double __cdecl pow(double, double);
int _fltused = 0;
BOOL WINAPI DllMainCRTStartup(HINSTANCE, DWORD, void*) { return TRUE; }
}

namespace cpu {

namespace system {

uint32_t* takeCodeRoom(size_t size) {
    void* at = nullptr;
    SIZE_T whole = size;
    // As high as possible: the lower part belongs to the program.
#ifdef __arm64ec__
    // Marked as code for the processor itself, or it would be taken for x86 code.
    struct { uint64_t kind, value; } parameters[2] = {{5, 0x40}, {}};
    // Libraries lie in 4 GB of their own. Code right behind these finds what is in there from where it is itself.
    constexpr uint64_t RANGE = 1ull << 32;
    struct { uint64_t lowest, highest, multipleOf; } where = {(uint64_t(&NtClose) | (RANGE - 1)) + 1, 0, 0};
    where.highest = where.lowest + RANGE / 4 - 1;
    parameters[1] = {1, uint64_t(&where)};
    NTSTATUS status = NtAllocateVirtualMemoryEx(nt::PROCESS, &at, &whole, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE, parameters, 2);
    if (status) {
        at = nullptr;
        whole = size;
        status = NtAllocateVirtualMemoryEx(nt::PROCESS, &at, &whole, MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN, PAGE_EXECUTE_READWRITE, parameters, 1);
    }
#else
    const NTSTATUS status = NtAllocateVirtualMemory(nt::PROCESS, &at, 0, &whole, MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN, PAGE_EXECUTE_READWRITE);
#endif
    return status ? nullptr : static_cast<uint32_t*>(at);
}

void giveCodeRoom(uint32_t* room, size_t) {
    void* at = room;
    SIZE_T whole = 0;
    NtFreeVirtualMemory(nt::PROCESS, &at, &whole, MEM_RELEASE);
}

void* takeRoom(size_t size) {
    void* at = nullptr;
    SIZE_T whole = size;
    if (NtAllocateVirtualMemory(nt::PROCESS, &at, 0, &whole, MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN, PAGE_READWRITE)) {
        NtTerminateProcess(nt::PROCESS, STATUS_NO_MEMORY);
    }
    return at;
}

void giveRoom(void* room, size_t size) { giveCodeRoom(static_cast<uint32_t*>(room), size); }

// Windows only says that what was there may be gone after this. Wine sees to it that it is.
void emptyRoom(void* from, size_t size) {
    SIZE_T whole = size;
    NtAllocateVirtualMemory(nt::PROCESS, &from, 0, &whole, MEM_RESET, PAGE_READWRITE);
}

// What the processor says about its caches.
static uint64_t caches() {
    // On some systems every look at this register is a call of the kernel.
    static uint64_t known = 0;
    uint64_t kinds = __atomic_load_n(&known, __ATOMIC_RELAXED);
    if (!kinds) {
        asm volatile("mrs %0, ctr_el0" : "=r"(kinds));
        __atomic_store_n(&known, kinds, __ATOMIC_RELAXED);
    }
    return kinds;
}

void clean(uint32_t* from, uint32_t* to) {
    const uint64_t kinds = caches();
    const uint64_t data = 4ull << (kinds >> 16 & 15), code = 4ull << (kinds & 15), end = uint64_t(to);
    // Some processors keep both caches alike by themselves, and say so.
    if (!(kinds >> 28 & 1)) for (uint64_t at = uint64_t(from) & ~(data - 1); at < end; at += data) asm volatile("dc cvau, %0" : : "r"(at) : "memory");
    asm volatile("dsb ish" : : : "memory");
    if (!(kinds >> 29 & 1)) for (uint64_t at = uint64_t(from) & ~(code - 1); at < end; at += code) asm volatile("ic ivau, %0" : : "r"(at) : "memory");
    asm volatile("dsb ish; isb" : : : "memory");
}

void cleanWords(uint32_t* const* words, size_t count) {
    if (!count) return;
    const uint64_t kinds = caches();
    if (!(kinds >> 28 & 1)) for (size_t n = 0; n < count; n++) asm volatile("dc cvau, %0" : : "r"(words[n]) : "memory");
    asm volatile("dsb ish" : : : "memory");
    if (!(kinds >> 29 & 1)) for (size_t n = 0; n < count; n++) asm volatile("ic ivau, %0" : : "r"(words[n]) : "memory");
    asm volatile("dsb ish; isb" : : : "memory");
}

uint64_t ticks() {
    uint64_t now, rate;
    asm volatile("isb; mrs %0, cntvct_el0" : "=r"(now));
    asm volatile("mrs %0, cntfrq_el0" : "=r"(rate));
    // As if the processor counted a thousand million times a second, whatever this one does.
    return now / rate * 1000000000 + now % rate * 1000000000 / rate;
}

constexpr auto WHAT_IT_IS = static_cast<THREADINFOCLASS>(0), HOW_URGENT_IT_IS = static_cast<THREADINFOCLASS>(3), WHERE_IT_MAY_RUN = static_cast<THREADINFOCLASS>(4);
struct Thread { NTSTATUS exit; void* block; void* id[2]; uint64_t affinity; LONG priority[2]; };

// The fastest cores, as the system beneath Windows says. Nothing where it does not say anything.
static uint64_t fastestCores() {
    WCHAR name[] = L"\\??\\unix\\sys\\devices\\system\\cpu\\cpu00\\cpufreq\\cpuinfo_max_freq";
    WCHAR* number = name;
    while (*number != L'0') number++;
    uint32_t most = 0;
    uint64_t fastest = 0;
    for (uint32_t core = 0; core < 64; core++) {
        WCHAR now[sizeof(name) / 2];
        memcpy(now, name, sizeof(name));
        WCHAR* at = now + (number - name);
        if (core >= 10) *at++ = WCHAR(L'0' + core / 10);
        *at++ = WCHAR(L'0' + core % 10);
        memcpy(at, number + 2, sizeof(name) - size_t(number + 2 - name) * 2);
        char text[16];
        const size_t size = nt::readFile(now, text, sizeof(text));
        if (!size) break;
        uint32_t speed = 0;
        for (size_t n = 0; n < size && text[n] >= '0' && text[n] <= '9'; n++) speed = speed * 10 + uint32_t(text[n] - '0');
        if (speed > most) fastest = 0;
        if (speed >= most) fastest |= 1ull << core;
        if (speed > most) most = speed;
    }
    return fastest;
}

FastestCore::FastestCore() {
    uint64_t fastest = fastestCores();
    Thread now = {};
    if (!fastest || NtQueryInformationThread(nt::THREAD, WHAT_IT_IS, &now, sizeof(now), nullptr) || !(fastest & now.affinity)) return;
    fastest &= now.affinity;
    if (fastest != now.affinity && !NtSetInformationThread(nt::THREAD, WHERE_IT_MAY_RUN, &fastest, sizeof(fastest))) before = now.affinity;
}

FastestCore::~FastestCore() {
    if (before) NtSetInformationThread(nt::THREAD, WHERE_IT_MAY_RUN, &before, sizeof(before));
}

// At the end of a program all threads but one are over at once, whatever they were in the middle of. If that
// was waiting, Windows' own list of who waits may stay locked for good, so nobody looks into it any more.
uint64_t freeMemory() {
    // Not every version has as much to tell, so there is room for more. Behind four numbers of 64 bits and
    // three of 32 comes how many pages are free, for which Wine takes what Linux calls available.
    alignas(8) uint32_t now[256];
    if (NtQuerySystemInformation(SystemPerformanceInformation, now, sizeof(now), nullptr)) return 0;
    return uint64_t(now[11]) * 4096;
}

// Waiting here is never with RtlWaitOnAddress. That sleeps on the one alert that each thread has, which the
// program's own waits sleep on too: one that has noted down it waits, and on its way to sleep comes upon a lock of
// ours, would have its wake taken by this wait, and sleep for good. So there are semaphores of our own, one for
// all the addresses that fall together. A wake is for all of them, and everybody who waits looks again.
namespace {

struct Bell { HANDLE semaphore; LONG waiting; };
constinit Bell bells[64] = {};
Bell& bellOf(const uint32_t* value) { return bells[(reinterpret_cast<uintptr_t>(value) >> 2) % 64]; }

// Made when it is first waited on. Nothing if there is no room for one.
HANDLE semaphoreOf(Bell& bell) {
    if (HANDLE const known = __atomic_load_n(&bell.semaphore, __ATOMIC_ACQUIRE)) return known;
    HANDLE made = nullptr, other = nullptr;
    if (NtCreateSemaphore(&made, SEMAPHORE_ALL_ACCESS, nullptr, 0, 0x7FFFFFFF)) return nullptr;
    if (__atomic_compare_exchange_n(&bell.semaphore, &other, made, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return made;
    NtClose(made);
    return other;
}

}  // namespace

void waitWhile(const uint32_t* value, uint32_t is, uint32_t longest) {
    LARGE_INTEGER time;
    time.QuadPart = -10000 * int64_t(longest);  // so long from now
    Bell& bell = bellOf(value);
    HANDLE const semaphore = semaphoreOf(bell);
    __atomic_add_fetch(&bell.waiting, 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(value, __ATOMIC_SEQ_CST) == is) {
        if (!semaphore) time.QuadPart = -10000;
        NtWaitForSingleObject(semaphore ? semaphore : nt::THREAD, FALSE, &time);
    }
    __atomic_sub_fetch(&bell.waiting, 1, __ATOMIC_SEQ_CST);
}
void wakeAll(const uint32_t* value) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    Bell& bell = bellOf(value);
    if (const LONG waiting = __atomic_load_n(&bell.waiting, __ATOMIC_SEQ_CST)) {
        if (HANDLE const semaphore = __atomic_load_n(&bell.semaphore, __ATOMIC_ACQUIRE)) NtReleaseSemaphore(semaphore, waiting, nullptr);
    }
}
void wake(const uint32_t* value) { wakeAll(value); }

namespace {

struct Work {
    void (*what)(void*);
    void* with;
};

ULONG WINAPI workAside(void* given) {
#ifdef __arm64ec__
    // Memory that we ask for ourselves is no news for us.
    (*reinterpret_cast<uint8_t**>(nt::thread() + 0x1788))[1] = 1;
#endif
    const Work work = *static_cast<Work*>(given);
    delete static_cast<Work*>(given);
    Thread now = {};
    if (!NtQueryInformationThread(nt::THREAD, WHAT_IT_IS, &now, sizeof(now), nullptr)) {
        uint64_t others = now.affinity & ~fastestCores();
        if (others && others != now.affinity) NtSetInformationThread(nt::THREAD, WHERE_IT_MAY_RUN, &others, sizeof(others));
    }
    LONG less = -2;
    NtSetInformationThread(nt::THREAD, HOW_URGENT_IT_IS, &less, sizeof(less));
    work.what(work.with);
    // No library was told of this thread, so none is told that it is over.
    NtTerminateThread(nt::THREAD, 0);
    return 0;
}

}  // namespace

bool startThread(void (*what)(void*), void* with) {
    constexpr ULONG NO_LIBRARIES = 0x2 | 0x20;
    auto* const work = new Work{what, with};
    HANDLE thread = nullptr;
    if (NtCreateThreadEx(&thread, THREAD_ALL_ACCESS, nullptr, nt::PROCESS, workAside, work, NO_LIBRARIES, 0, 0x10000, 0x40000, nullptr)) {
        delete work;
        return false;
    }
    NtClose(thread);
    return true;
}

uint32_t self() { return *reinterpret_cast<uint32_t*>(nt::thread() + 0x48); }

// How often a thread was stopped without being let go on.
static ULONG timesStopped(HANDLE thread) {
    const auto TIMES_STOPPED = static_cast<THREADINFOCLASS>(35);
    ULONG times = 0;
    // Where Windows does not tell, stopping it once more and taking that back does.
    if (NtQueryInformationThread(thread, TIMES_STOPPED, &times, sizeof(times), nullptr) && !NtSuspendThread(thread, &times)) {
        NtResumeThread(thread, nullptr);
    }
    return times;
}

bool rescue(Lock& lock, Seen& seen) {
    // Whoever stopped the thread may let it go on just while we have it going ourselves. That would
    // be lost, and the thread would stand still for good. Programs that only take a look, as
    // browsers do all the time, are done in far less than this. One that stays stopped for longer
    // was most likely stopped by a thread that waits for the lock itself.
    constexpr uint64_t LONG_ENOUGH = 30000000;
    uint64_t now = __atomic_load_n(&lock.word, __ATOMIC_ACQUIRE);
    const uint32_t owner = uint32_t(now) & ~1u, me = self();
    // One helper is enough.
    if (!owner || owner == PASSING || now >> 32) return false;
    HANDLE thread = nullptr;
    OBJECT_ATTRIBUTES none = {};
    none.Length = sizeof(none);
    struct { HANDLE process, thread; } id = {nullptr, reinterpret_cast<HANDLE>(uint64_t(owner))};
    const NTSTATUS failed = NtOpenThread(&thread, THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, &none, &id);
    // At the end of a program all threads but one are over at once, whatever they had.
    Thread state = {};
    const bool isOver = failed ? failed == STATUS_INVALID_CID :
        !NtQueryInformationThread(thread, WHAT_IT_IS, &state, sizeof(state), nullptr) && state.exit != STATUS_PENDING;
    if (failed || isOver) {
        if (!failed) NtClose(thread);
        return isOver && (uint32_t(now) & ~1u) == owner && lock.change(now, me | 1);
    }
    // Whether it has stood still for so long, and with the lock all the time.
    const auto stands = [&] {
        const uint32_t turn = __atomic_load_n(&lock.turn, __ATOMIC_RELAXED);
        const uint64_t time = ticks();
        if (!timesStopped(thread)) seen.owner = 0;
        else if (seen.owner != owner || seen.turn != turn) seen = {owner, turn, time};
        else return time - seen.since >= LONG_ENOUGH;
        return false;
    };
    // From then on the owner can only give the lock to us.
    bool found = stands(), next = false;
    while (found && !next && uint32_t(now | 1) == (owner | 1) && !(now >> 32)) {
        next = lock.change(now, uint64_t(me) << 32 | owner | 1);
    }
    if (!next) {
        NtClose(thread);
        return false;
    }
    __atomic_store_n(&lock.held, owner, __ATOMIC_RELEASE);
    ULONG times = 0;
    for (;; found = stands()) {
        now = __atomic_load_n(&lock.word, __ATOMIC_ACQUIRE);
        if ((uint32_t(now) & ~1u) == me) break;
        if (found) {
            for (ULONG before = 0; !NtResumeThread(thread, &before) && before;) {
                times++;
                if (before == 1) break;
            }
            seen.owner = 0;
        }
        waitWhile(lock.half(), uint32_t(now));
    }
    if (times) {
        for (ULONG n = 0; n < times; n++) NtSuspendThread(thread, nullptr);
        // This waits until the thread really stands still.
        alignas(16) CONTEXT context;
        context.ContextFlags = CONTEXT_CONTROL;
        NtGetContextThread(thread, &context);
    }
    NtClose(thread);
    __atomic_store_n(&lock.held, 0, __ATOMIC_RELEASE);
    wake(&lock.held);
    return true;
}

double sine(double x) { return ::sin(x); }
double cosine(double x) { return ::cos(x); }
double tangent(double x) { return ::tan(x); }
double angle(double y, double x) { return ::atan2(y, x); }
double logarithm(double x) { return ::log(x); }
double twoToThe(double x) { return ::pow(2, x); }

}  // namespace system

namespace nt {

bool isSet(const WCHAR* name, bool otherwise) {
    WCHAR text[8];
    UNICODE_STRING key, value = {0, sizeof(text), text};
    RtlInitUnicodeString(&key, name);
    if (RtlQueryEnvironmentVariable_U(nullptr, &key, &value) || !value.Length) return otherwise;
    return text[0] != L'0';
}

// Nothing, if that is not possible.
static HANDLE open(const WCHAR* name, ACCESS_MASK access, ULONG sharing, ULONG how, ULONG options, ULONG_PTR* result = nullptr) {
    UNICODE_STRING text;
    RtlInitUnicodeString(&text, name);
    OBJECT_ATTRIBUTES what = {};
    what.Length = sizeof(what);
    what.ObjectName = &text;
    HANDLE file = nullptr;
    IO_STATUS_BLOCK status = {};
    if (NtCreateFile(&file, access, &what, &status, nullptr, 0, sharing, how, FILE_SYNCHRONOUS_IO_NONALERT | options, nullptr, 0)) return nullptr;
    if (result) *result = status.Information;
    return file;
}

size_t readFile(const WCHAR* name, void* to, size_t size) {
    const HANDLE file = open(name, FILE_GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN, FILE_NON_DIRECTORY_FILE);
    if (!file) return 0;
    LARGE_INTEGER from = {};
    IO_STATUS_BLOCK status = {};
    const NTSTATUS failed = NtReadFile(file, nullptr, nullptr, nullptr, &status, to, ULONG(size), &from, nullptr);
    NtClose(file);
    return failed ? 0 : size_t(status.Information);
}

void addToFile(const WCHAR* name, uint32_t kind, const void* what, size_t size) {
    // Another program may do the same just now. Then this one has to do without.
    ULONG_PTR result = 0;
    const HANDLE file = open(name, FILE_GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE, &result);
    if (!file) return;
    const auto write = [&](const void* from, size_t count) {
        LARGE_INTEGER atTheEnd;
        atTheEnd.QuadPart = -1;
        IO_STATUS_BLOCK status = {};
        NtWriteFile(file, nullptr, nullptr, nullptr, &status, from, ULONG(count), &atTheEnd, nullptr);
    };
    if (result == FILE_CREATED) write(&kind, sizeof(kind));
    write(what, size);
    NtClose(file);
}

void makeFolder(const WCHAR* name) {
    if (const HANDLE folder = open(name, FILE_LIST_DIRECTORY | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN_IF, FILE_DIRECTORY_FILE)) NtClose(folder);
}

void say(const char* words, uint64_t number) {
    char line[160];
    size_t length = 0;
    for (; *words && length < 120; words++) line[length++] = *words;
    line[length++] = ' ';
    for (int shift = 60; shift >= 0; shift -= 4) {
        if (shift && !(number >> shift)) continue;
        line[length++] = "0123456789abcdef"[number >> shift & 15];
    }
    line[length++] = '\n';
    line[length] = 0;
    __wine_dbg_output(line);
}

}  // namespace nt

}  // namespace cpu

namespace {

// One of our own, with a lock of our own: a thread that the program stopped may hold on to the one
// everybody uses.
constinit cpu::system::Lock heapLock;
void* heap() {
    static constinit void* own = nullptr;
    constexpr ULONG NO_LOCK = 1, GROWS = 2;
    if (!own) own = RtlCreateHeap(NO_LOCK | GROWS, nullptr, 0, 0, nullptr, nullptr);
    return own;
}

[[noreturn]] void stop() {
    NtTerminateProcess(cpu::nt::PROCESS, STATUS_NO_MEMORY);
    __builtin_trap();
}

}  // namespace

void* operator new(size_t size) {
    const cpu::system::Holding holding(heapLock);
    void* const at = RtlAllocateHeap(heap(), 0, size ? size : 1);
    if (!at) stop();
    return at;
}
void* operator new[](size_t size) { return operator new(size); }
void operator delete(void* at) noexcept {
    if (!at) return;
    const cpu::system::Holding holding(heapLock);
    RtlFreeHeap(heap(), 0, at);
}
void operator delete[](void* at) noexcept { operator delete(at); }
void operator delete(void* at, size_t) noexcept { operator delete(at); }
void operator delete[](void* at, size_t) noexcept { operator delete(at); }

extern "C" void __cxa_pure_virtual() { stop(); }

void std::__libcpp_verbose_abort(const char*, ...) noexcept { stop(); }
