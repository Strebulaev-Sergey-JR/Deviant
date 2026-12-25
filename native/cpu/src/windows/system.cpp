// What the translator needs of the system, asked of the lowest library of Windows alone.
#include "../system.h"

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
    struct { uint64_t kind, value; } parameter = {5, 0x40};
    const NTSTATUS status = NtAllocateVirtualMemoryEx(nt::PROCESS, &at, &whole, MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN, PAGE_EXECUTE_READWRITE, &parameter, 1);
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

void clean(uint32_t* from, uint32_t* to) {
    uint64_t kinds;
    asm volatile("mrs %0, ctr_el0" : "=r"(kinds));
    const uint64_t data = 4ull << (kinds >> 16 & 15), code = 4ull << (kinds & 15), end = uint64_t(to);
    // Some processors keep both caches alike by themselves, and say so.
    if (!(kinds >> 28 & 1)) for (uint64_t at = uint64_t(from) & ~(data - 1); at < end; at += data) asm volatile("dc cvau, %0" : : "r"(at) : "memory");
    asm volatile("dsb ish" : : : "memory");
    if (!(kinds >> 29 & 1)) for (uint64_t at = uint64_t(from) & ~(code - 1); at < end; at += code) asm volatile("ic ivau, %0" : : "r"(at) : "memory");
    asm volatile("dsb ish; isb" : : : "memory");
}

uint64_t ticks() {
    uint64_t now, rate;
    asm volatile("isb; mrs %0, cntvct_el0" : "=r"(now));
    asm volatile("mrs %0, cntfrq_el0" : "=r"(rate));
    // As if the processor counted a thousand million times a second, whatever this one does.
    return now / rate * 1000000000 + now % rate * 1000000000 / rate;
}

void waitWhile(const uint32_t* value, uint32_t is) { RtlWaitOnAddress(value, &is, 4, nullptr); }
void wake(const uint32_t* value) { RtlWakeAddressSingle(value); }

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

bool hasNewerLoads() {
    // The system answers this in place of the processor.
    uint64_t features;
    asm volatile("mrs %0, S3_0_C0_C6_1" : "=r"(features));
    return features >> 20 & 15;
}

}  // namespace nt

}  // namespace cpu

namespace {

void* heap() {
    // The place of the heap in the process block, behind the thread block's pointer to it.
    return *reinterpret_cast<void**>(*reinterpret_cast<uint8_t**>(cpu::nt::thread() + 0x60) + 0x30);
}

[[noreturn]] void stop() {
    NtTerminateProcess(cpu::nt::PROCESS, STATUS_NO_MEMORY);
    __builtin_trap();
}

}  // namespace

void* operator new(size_t size) {
    void* const at = RtlAllocateHeap(heap(), 0, size ? size : 1);
    if (!at) stop();
    return at;
}
void* operator new[](size_t size) { return operator new(size); }
void operator delete(void* at) noexcept { if (at) RtlFreeHeap(heap(), 0, at); }
void operator delete[](void* at) noexcept { operator delete(at); }
void operator delete(void* at, size_t) noexcept { operator delete(at); }
void operator delete[](void* at, size_t) noexcept { operator delete(at); }

extern "C" void __cxa_pure_virtual() { stop(); }

void std::__libcpp_verbose_abort(const char*, ...) noexcept { stop(); }
