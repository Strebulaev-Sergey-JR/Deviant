// Runs 32-bit programs for Wine, in the place of a processor that could do so by itself. Wine calls
// the functions below; what each has to do is laid down by Windows' own layer for such programs.
#include <cstring>
#include <new>

#include "../cpu.h"
#include "nt.h"
#include "pages.h"

extern "C" {
NTSYSAPI NTSTATUS NTAPI Wow64RaiseException(int, EXCEPTION_RECORD*);
NTSYSAPI NTSTATUS NTAPI Wow64SystemServiceEx(UINT, UINT*);
}

namespace cpu {

namespace {

struct Thread {
    State state;
};

alignas(Machine) uint8_t machineRoom[sizeof(Machine)];
alignas(Pages) uint8_t pagesRoom[sizeof(Pages)];
Machine& machine() { return *std::launder(reinterpret_cast<Machine*>(machineRoom)); }
Pages& pages() { return *std::launder(reinterpret_cast<Pages*>(pagesRoom)); }

// Two calls out of the program: to the system, and to the parts of Wine outside of Windows.
constexpr uint8_t TO_SYSTEM = 0x2E, TO_UNIX = 0x2F;
uint8_t* gates;
NTSTATUS (*unixCall)(uint64_t, unsigned, void*);

struct Reserved {
    uint16_t flags, machine;
    WOW64_CONTEXT context;
};
constexpr uint16_t WAS_SET = 1;
Reserved& reserved() { return *static_cast<Reserved*>(nt::slot(nt::SLOT_CPU)); }
State& current() { return static_cast<Thread*>(nt::slot(nt::SLOT_OWN))->state; }

// ---- The state as Windows writes it down ----

void store(const State& state, WOW64_CONTEXT& c) {
    c.Eax = uint32_t(state.gpr[0]);
    c.Ecx = uint32_t(state.gpr[1]);
    c.Edx = uint32_t(state.gpr[2]);
    c.Ebx = uint32_t(state.gpr[3]);
    c.Esp = uint32_t(state.gpr[4]);
    c.Ebp = uint32_t(state.gpr[5]);
    c.Esi = uint32_t(state.gpr[6]);
    c.Edi = uint32_t(state.gpr[7]);
    c.Eip = uint32_t(state.pc);
    c.EFlags = state.flags();
    state.saveFloat(c.ExtendedRegisters);
    auto& f = c.FloatSave;
    f.ControlWord = 0xFFFF0000 | state.control;
    f.StatusWord = 0xFFFF0000 | state.status | state.top << 11;
    f.TagWord = 0xFFFF0000;
    for (uint32_t n = 0; n < 8; n++) if (state.top == 0 || n < state.top) f.TagWord |= 3u << 2 * n;
    for (int n = 0; n < 8; n++) memcpy(f.RegisterArea + 10 * n, c.ExtendedRegisters + 32 + 16 * n, 10);
}

void load(State& state, const WOW64_CONTEXT& c) {
    const uint32_t registers[8] = {c.Eax, c.Ecx, c.Edx, c.Ebx, c.Esp, c.Ebp, c.Esi, c.Edi};
    for (int n = 0; n < 8; n++) state.gpr[n] = registers[n];
    state.pc = c.Eip;
    state.setFlags(c.EFlags);
    state.loadFloat(c.ExtendedRegisters);
}

// ---- Leaving the program ----

void raise(NTSTATUS code, uint64_t address, uint32_t count = 0, uint64_t first = 0, uint64_t second = 0) {
    EXCEPTION_RECORD record = {};
    record.ExceptionCode = DWORD(code);
    record.ExceptionAddress = reinterpret_cast<void*>(address);
    record.NumberParameters = count;
    record.ExceptionInformation[0] = first;
    record.ExceptionInformation[1] = second;
    Wow64RaiseException(-1, &record);
}

// The number is one that the processor itself has for what happened.
void raise(int number) {
    EXCEPTION_RECORD record = {};
    Wow64RaiseException(number, &record);
}

void callOut(State& state, bool system) {
    Reserved& r = reserved();
    const auto* stack = reinterpret_cast<uint32_t*>(state.gpr[4]);
    state.pc = stack[0];
    state.gpr[4] += system ? 4 : 20;
    store(state, r.context);
    NTSTATUS status;
    if (system) {
        status = Wow64SystemServiceEx(UINT(state.gpr[0]), reinterpret_cast<UINT*>(const_cast<uint32_t*>(stack + 2)));
    } else {
        uint64_t handle;
        memcpy(&handle, stack + 1, 8);
        status = unixCall(handle, stack[3], reinterpret_cast<void*>(uint64_t(stack[4])));
    }
    r.context.Eax = DWORD(status);
    state.gpr[0] = uint32_t(status);
}

void unknown(State& state) {
    uint8_t byte;
    if (!pages().read(state.pc, &byte, 1)) return raise(STATUS_ACCESS_VIOLATION, state.pc, 2, 8, state.pc);
    nt::say("cpu: an instruction that is not known at", state.pc);
    uint64_t bytes = 0;
    pages().read(state.pc, reinterpret_cast<uint8_t*>(&bytes), 8);
    nt::say("cpu: its bytes, last first:", bytes);
    raise(STATUS_ILLEGAL_INSTRUCTION, state.pc);
}

void readContext(Registers& to, const CONTEXT& from) {
    memcpy(to.x, from.X, sizeof(to.x));
    to.sp = from.Sp;
    to.pc = from.Pc;
    to.nzcv = from.Cpsr & 0xF0000000;
    memcpy(to.v, from.V, sizeof(to.v));
}

void writeContext(CONTEXT& to, const Registers& from) {
    memcpy(to.X, from.x, sizeof(from.x));
    to.Sp = from.sp;
    to.Pc = from.pc;
    memcpy(to.V, from.v, sizeof(from.v));
    to.Fpcr = 0;
}

}  // namespace

}  // namespace cpu

using namespace cpu;

#define EXPORT extern "C"

EXPORT NTSTATUS WINAPI BTCpuProcessInit() {
    new (pagesRoom) Pages;
    Options options;
    options.strict = nt::isSet(L"GAMEDECK_CPU_STRICT", true);
    options.newer = nt::hasNewerLoads();
    options.read = [](void*, uint64_t from, uint8_t* to, size_t count) { return pages().read(from, to, count); };
    options.loose = [](void*, uint64_t pc) { return pages().isLoose(pc); };
    new (machineRoom) Machine(options);
    if (!machine().ready()) return STATUS_NO_MEMORY;

    // The program finds these by address, so they have to lie where it can reach them.
    void* at = nullptr;
    SIZE_T size = Pages::SIZE;
    if (const NTSTATUS status = NtAllocateVirtualMemory(nt::PROCESS, &at, 0x7FFFFFFF, &size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) return status;
    gates = static_cast<uint8_t*>(at);
    const uint8_t system[] = {0xCD, TO_SYSTEM, 0xC3}, unixSide[] = {0xCD, TO_UNIX, 0xC3};
    memcpy(gates, system, 3);
    memcpy(gates + 16, unixSide, 3);
    ULONG old;
    NtProtectVirtualMemory(nt::PROCESS, &at, &size, PAGE_EXECUTE_READ, &old);

    UNICODE_STRING library;
    RtlInitUnicodeString(&library, L"ntdll.dll");
    HMODULE module;
    ANSI_STRING name;
    RtlInitAnsiString(&name, "__wine_unix_call_dispatcher");
    void* dispatcher;
    if (LdrGetDllHandle(nullptr, nullptr, &library, &module) || LdrGetProcedureAddress(module, &name, 0, &dispatcher)) return STATUS_ENTRYPOINT_NOT_FOUND;
    unixCall = *static_cast<NTSTATUS (**)(uint64_t, unsigned, void*)>(dispatcher);

    // Tells Wine that the processor is made of software.
    static_cast<ULONG*>(nt::slot(nt::SLOT_INFO))[1] |= 2;
    return STATUS_SUCCESS;
}

EXPORT void WINAPI BTCpuProcessTerm(HANDLE, BOOL, NTSTATUS) {}

EXPORT NTSTATUS WINAPI BTCpuThreadInit() {
    auto* thread = new Thread;
    // FS points to the block of the thread that 32-bit code knows, which lies behind the other.
    auto* const block = reinterpret_cast<uint8_t*>(NtCurrentTeb());
    thread->state.segment[0] = uint64_t(block) + uint64_t(int64_t(*reinterpret_cast<int32_t*>(block + 0x180C)));
    nt::slot(nt::SLOT_OWN) = thread;
    return STATUS_SUCCESS;
}

EXPORT NTSTATUS WINAPI BTCpuThreadTerm(HANDLE thread, LONG) {
    if (thread != nt::THREAD || !nt::slot(nt::SLOT_OWN)) return STATUS_SUCCESS;
    machine().forgetThread(current());
    delete static_cast<Thread*>(nt::slot(nt::SLOT_OWN));
    nt::slot(nt::SLOT_OWN) = nullptr;
    return STATUS_SUCCESS;
}

EXPORT void* WINAPI BTCpuGetBopCode() { return gates; }
EXPORT void* WINAPI __wine_get_unix_opcode() { return gates + 16; }

EXPORT void WINAPI BTCpuSimulate() {
    State& state = current();
    Reserved& r = reserved();
    r.flags &= uint16_t(~WAS_SET);
    load(state, r.context);
    for (;;) {
        const Stop stop = machine().run(state, ~0ull);
        const uint64_t number = state.argument[0], from = state.pc - 2 - uint64_t(gates);
        if (stop == Stop::Interrupt && (from == 0 || from == 16)) {
            callOut(state, number == TO_SYSTEM);
        } else {
            store(state, r.context);
            switch (stop) {
                case Stop::Breakpoint: raise(3); break;
                case Stop::DivideError: raise(0); break;
                case Stop::Interrupt: raise(int(number)); break;
                case Stop::Trap: {
                    uint8_t byte = 0;
                    pages().read(state.pc, &byte, 1);
                    raise(byte == 0x0F ? 6 : 0x0D);
                    break;
                }
                case Stop::Full:
                    nt::say("cpu: no room for more code at", state.pc);
                    NtTerminateProcess(nt::PROCESS, STATUS_NO_MEMORY);
                    break;
                default: unknown(state); break;
            }
        }
        if (!(r.flags & WAS_SET)) continue;
        r.flags &= uint16_t(~WAS_SET);
        load(state, r.context);
    }
}

EXPORT NTSTATUS WINAPI BTCpuGetContext(HANDLE thread, HANDLE, void*, WOW64_CONTEXT* context) { return RtlWow64GetThreadContext(thread, context); }
EXPORT NTSTATUS WINAPI BTCpuSetContext(HANDLE thread, HANDLE, void*, WOW64_CONTEXT* context) { return RtlWow64SetThreadContext(thread, context); }

// Something stopped the thread. If that was inside the program, its state is written down, and the
// thread is made to look as if it had just left the program in an orderly way.
EXPORT NTSTATUS WINAPI BTCpuResetToConsistentState(EXCEPTION_POINTERS* pointers) {
    EXCEPTION_RECORD& record = *pointers->ExceptionRecord;
    CONTEXT& context = *pointers->ContextRecord;
    auto* thread = static_cast<Thread*>(nt::slot(nt::SLOT_OWN));
    const bool failed = record.ExceptionCode == DWORD(STATUS_ACCESS_VIOLATION) && record.NumberParameters >= 2;
    const uint64_t address = failed ? record.ExceptionInformation[1] : 0;
    if (record.ExceptionCode == DWORD(STATUS_DATATYPE_MISALIGNMENT) && machine().unaligned(reinterpret_cast<void*>(context.Pc))) {
        NtContinue(&context, FALSE);
    }
    const bool changesCode = failed && record.ExceptionInformation[0] == 1 && pages().release(address);
    if (changesCode) machine().forget(address & ~(Pages::SIZE - 1), Pages::SIZE);
    if (!thread) {
        if (changesCode) NtContinue(&context, FALSE);
        return STATUS_SUCCESS;
    }
    State& state = thread->state;
    Registers registers;
    readContext(registers, context);
    const bool helping = state.helping;
    const bool inside = (helping || machine().holds(reinterpret_cast<void*>(context.Pc))) && machine().capture(state, registers);
    if (changesCode) {
        // Where the code changes itself, what follows the write may be new already.
        if (inside && !helping && address >> 12 == state.pc >> 12) {
            state.once = 1;
            machine().leave(state, registers);
            writeContext(context, registers);
        }
        NtContinue(&context, FALSE);
    }
    if (!inside) return STATUS_SUCCESS;
    store(state, reserved().context);
    machine().leave(state, registers);
    writeContext(context, registers);
    record.ExceptionAddress = reinterpret_cast<void*>(state.pc);
    return STATUS_SUCCESS;
}

EXPORT BOOLEAN WINAPI BTCpuIsProcessorFeaturePresent(UINT feature) {
    switch (feature) {
        case PF_COMPARE_EXCHANGE_DOUBLE: case PF_MMX_INSTRUCTIONS_AVAILABLE: case PF_XMMI_INSTRUCTIONS_AVAILABLE:
        case PF_RDTSC_INSTRUCTION_AVAILABLE: case PF_XMMI64_INSTRUCTIONS_AVAILABLE: case PF_SSE3_INSTRUCTIONS_AVAILABLE:
        case PF_NX_ENABLED: case PF_FASTFAIL_AVAILABLE: case PF_SSSE3_INSTRUCTIONS_AVAILABLE: case PF_SSE4_1_INSTRUCTIONS_AVAILABLE:
        case PF_SSE4_2_INSTRUCTIONS_AVAILABLE: case PF_RDTSCP_INSTRUCTION_AVAILABLE: return TRUE;
        default: return FALSE;
    }
}

EXPORT void WINAPI BTCpuUpdateProcessorInformation(void* information) {
    // An Intel processor of the sixth family, the same as CPUID tells.
    struct Information { USHORT architecture, level, revision, processors; ULONG features; };
    auto& i = *static_cast<Information*>(information);
    i.architecture = PROCESSOR_ARCHITECTURE_INTEL;
    i.level = 6;
    i.revision = 0x0F00;
}

// ---- News about memory ----

static void changed(const void* at, uint64_t size) {
    if (!size) size = Pages::SIZE;
    pages().drop(uint64_t(at), size);
    machine().forget(uint64_t(at) & ~(Pages::SIZE - 1), size + Pages::SIZE);
}

// Of the memory around an address that was mapped or taken at once.
static void allChanged(const void* at) {
    MEMORY_BASIC_INFORMATION info;
    auto* place = static_cast<const uint8_t*>(at);
    void* whole = nullptr;
    while (!NtQueryVirtualMemory(nt::PROCESS, place, 0, &info, sizeof(info), nullptr) && info.State != MEM_FREE) {
        if (!whole) whole = info.AllocationBase;
        if (info.AllocationBase != whole) break;
        changed(info.BaseAddress, info.RegionSize);
        place = static_cast<uint8_t*>(info.BaseAddress) + info.RegionSize;
        if (uint64_t(place) >> 32) break;
    }
}

EXPORT void WINAPI BTCpuFlushInstructionCache2(const void* at, SIZE_T size) { machine().forget(uint64_t(at), size); }
EXPORT void WINAPI BTCpuFlushInstructionCacheHeavy(const void* at, SIZE_T size) {
    if (at) machine().forget(uint64_t(at), size);
    else machine().forget(0, 1ull << 32);
}
EXPORT void WINAPI BTCpuNotifyMemoryDirty(void* at, SIZE_T size) { changed(at, size); }
EXPORT NTSTATUS WINAPI BTCpuNotifyMapViewOfSection(void*, void* at, void*, SIZE_T size, ULONG, ULONG) {
    changed(at, size);
    return STATUS_SUCCESS;
}
EXPORT void WINAPI BTCpuNotifyUnmapViewOfSection(void* at, BOOL after, NTSTATUS) { if (!after) allChanged(at); }
EXPORT void WINAPI BTCpuNotifyMemoryAlloc(void* at, SIZE_T size, ULONG, ULONG, BOOL after, NTSTATUS status) {
    if (after && !status) changed(at, size);
}
EXPORT void WINAPI BTCpuNotifyMemoryFree(void* at, SIZE_T size, ULONG, BOOL after, NTSTATUS) {
    if (after) return;
    if (size) changed(at, size);
    else allChanged(at);
}
EXPORT void WINAPI BTCpuNotifyMemoryProtect(void* at, SIZE_T size, ULONG, BOOL, NTSTATUS) { changed(at, size); }
EXPORT void WINAPI BTCpuNotifyReadFile(HANDLE, void* at, SIZE_T size, BOOL after, NTSTATUS) { if (!after) changed(at, size); }
