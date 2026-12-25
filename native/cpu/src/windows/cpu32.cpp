// Runs 32-bit programs for Wine, in the place of a processor that could do so by itself. Wine calls
// the functions below; what each has to do is laid down by Windows' own layer for such programs.
#include <cstring>

#include "../cpu.h"
#include "../uneven.h"
#include "common.h"

extern "C" {
NTSYSAPI NTSTATUS NTAPI Wow64RaiseException(int, EXCEPTION_RECORD*);
NTSYSAPI NTSTATUS NTAPI Wow64SystemServiceEx(UINT, UINT*);
}

namespace cpu {

namespace {

// Two calls out of the program: to the system, and to the parts of Wine outside of Windows.
constexpr uint8_t TO_SYSTEM = 0x2E, TO_UNIX = 0x2F;
uint8_t* gates;
NTSTATUS (*unixCall)(uint64_t, unsigned, void*);

struct Reserved {
    uint16_t flags, machine;
    WOW64_CONTEXT context;
};
constexpr uint16_t WAS_SET = 1;

struct Own : State {
    uint32_t runs = 0;  // how often the program was entered
    uint32_t inside = 0;  // the state is here and not where Windows keeps it
};
Reserved& reserved() { return *static_cast<Reserved*>(nt::slot(nt::SLOT_CPU)); }
Own& current() { return *static_cast<Own*>(nt::slot(nt::SLOT_OWN)); }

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
    // That call is over, and nobody will come to look for it where calls are noted down.
    if (!((*reinterpret_cast<const uint64_t*>(state.returns) ^ state.pc) << 16)) state.returns += 16;
    store(state, r.context);
    current().inside = 0;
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
    complain(state.pc);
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
    if (!begin(false)) return STATUS_NO_MEMORY;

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
    auto* state = new Own;
    // FS points to the block of the thread that 32-bit code knows, which lies behind the other.
    auto* const block = nt::thread();
    state->segment[0] = uint64_t(block) + uint64_t(int64_t(*reinterpret_cast<int32_t*>(block + 0x180C)));
    nt::slot(nt::SLOT_OWN) = state;
    return STATUS_SUCCESS;
}

EXPORT NTSTATUS WINAPI BTCpuThreadTerm(HANDLE thread, LONG) {
    if (thread != nt::THREAD || !nt::slot(nt::SLOT_OWN)) return STATUS_SUCCESS;
    machine().forgetThread(current());
    delete &current();
    nt::slot(nt::SLOT_OWN) = nullptr;
    return STATUS_SUCCESS;
}

EXPORT void* WINAPI BTCpuGetBopCode() { return gates; }
EXPORT void* WINAPI __wine_get_unix_opcode() { return gates + 16; }

EXPORT void WINAPI BTCpuSimulate() {
    Own& state = current();
    Reserved& r = reserved();
    r.flags &= uint16_t(~WAS_SET);
    uint32_t runs = ++state.runs;
    load(state, r.context);
    for (;;) {
        state.inside = 1;
        const Stop stop = machine().run(state, ~0ull);
        const uint64_t number = state.argument[0], from = state.pc - 2 - uint64_t(gates);
        if (stop == Stop::Interrupt && (from == 0 || from == 16)) {
            callOut(state, number == TO_SYSTEM);
        } else {
            store(state, r.context);
            state.inside = 0;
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
        // Windows may have called back into the program meanwhile, which leaves its state behind.
        if (!(r.flags & WAS_SET) && runs == state.runs) continue;
        runs = state.runs;
        r.flags &= uint16_t(~WAS_SET);
        load(state, r.context);
    }
}

// The registers of another thread, which the program has stopped. If that was in the middle of its
// code, they are in the processor's registers and not where Windows keeps them.
static bool contextOf(HANDLE thread, WOW64_CONTEXT& to) {
    struct { NTSTATUS exit; uint8_t* block; void* id[2]; uint64_t affinity; LONG priority[2]; } basic;
    if (NtQueryInformationThread(thread, THREADINFOCLASS(0), &basic, sizeof(basic), nullptr) || !basic.block || basic.block == nt::thread()) return false;
    for (int tries = 0; tries < 50; tries++) {
        const Own* const own = *reinterpret_cast<Own**>(basic.block + 0x1480 + 8 * nt::SLOT_OWN);
        if (!own || !own->inside) return false;
        alignas(16) CONTEXT context;
        context.ContextFlags = CONTEXT_FULL;
        if (NtGetContextThread(thread, &context)) return false;
        Registers registers;
        readContext(registers, context);
        const bool inCode = own->helping || machine().holds(reinterpret_cast<void*>(context.Pc));
        State copy = *own;
        if (!inCode || machine().capture(copy, registers)) {
            store(copy, to);
            return true;
        }
        // Between both worlds there is a moment where the state is neither here nor there.
        ULONG before;
        NtResumeThread(thread, &before);
        NtYieldExecution();
        NtSuspendThread(thread, nullptr);
    }
    return false;
}

EXPORT NTSTATUS WINAPI BTCpuGetContext(HANDLE thread, HANDLE process, void*, WOW64_CONTEXT* context) {
    const NTSTATUS status = RtlWow64GetThreadContext(thread, context);
    WOW64_CONTEXT real;
    if (status || thread == nt::THREAD || process != nt::PROCESS || !contextOf(thread, real)) return status;
    const DWORD flags = context->ContextFlags;
    if (flags & 1) {  // where it is
        context->Ebp = real.Ebp;
        context->Eip = real.Eip;
        context->EFlags = real.EFlags;
        context->Esp = real.Esp;
    }
    if (flags & 2) {
        context->Edi = real.Edi;
        context->Esi = real.Esi;
        context->Ebx = real.Ebx;
        context->Edx = real.Edx;
        context->Ecx = real.Ecx;
        context->Eax = real.Eax;
    }
    if (flags & 8) context->FloatSave = real.FloatSave;
    if (flags & 0x20) memcpy(context->ExtendedRegisters, real.ExtendedRegisters, sizeof(real.ExtendedRegisters));
    return status;
}
// Newer kinds of Wine leave it to us to stop a thread of the same process. One that is stopped with a
// lock of ours goes on when somebody needs that.
EXPORT NTSTATUS WINAPI BTCpuSuspendLocalThread(HANDLE thread, ULONG* before) { return NtSuspendThread(thread, before); }
EXPORT NTSTATUS WINAPI BTCpuSetContext(HANDLE thread, HANDLE, void*, WOW64_CONTEXT* context) { return RtlWow64SetThreadContext(thread, context); }

// Something stopped the thread. If that was inside the program, its state is written down, and the
// thread is made to look as if it had just left the program in an orderly way.
EXPORT NTSTATUS WINAPI BTCpuResetToConsistentState(EXCEPTION_POINTERS* pointers) {
    EXCEPTION_RECORD& record = *pointers->ExceptionRecord;
    CONTEXT& context = *pointers->ContextRecord;
    auto* const own = static_cast<Own*>(nt::slot(nt::SLOT_OWN));
    const bool failed = record.ExceptionCode == DWORD(STATUS_ACCESS_VIOLATION) && record.NumberParameters >= 2;
    const uint64_t address = failed ? record.ExceptionInformation[1] : 0;
    if (record.ExceptionCode == DWORD(STATUS_DATATYPE_MISALIGNMENT) && machine().unaligned(reinterpret_cast<void*>(context.Pc))) {
        NtContinue(&context, FALSE);
    }
    const bool changesCode = failed && record.ExceptionInformation[0] == 1 && release(address);
    if (!own) {
        if (changesCode) NtContinue(&context, FALSE);
        return STATUS_SUCCESS;
    }
    State& state = *own;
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
    if (!inside) {
        // Windows' own code may have been asked for something at an odd address.
        if (record.ExceptionCode != DWORD(STATUS_DATATYPE_MISALIGNMENT)) return STATUS_SUCCESS;
        uint64_t x[32];
        memcpy(x, registers.x, sizeof(registers.x));
        x[31] = registers.sp;
        const int changed = doUneven(state, *reinterpret_cast<const uint32_t*>(context.Pc), x);
        if (changed == NOT_DONE) return STATUS_SUCCESS;
        if (changed != NOTHING_CHANGED) context.X[changed] = x[changed];
        context.Pc += 4;
        NtContinue(&context, FALSE);
    }
    store(state, reserved().context);
    machine().leave(state, registers);
    writeContext(context, registers);
    record.ExceptionAddress = reinterpret_cast<void*>(state.pc);
    return STATUS_SUCCESS;
}

EXPORT BOOLEAN WINAPI BTCpuIsProcessorFeaturePresent(UINT feature) { return hasFeature(feature); }

EXPORT void WINAPI BTCpuUpdateProcessorInformation(void* information) {
    describe(information, PROCESSOR_ARCHITECTURE_INTEL);
}

// ---- News about memory ----

EXPORT void WINAPI BTCpuFlushInstructionCache2(const void* at, SIZE_T size) { machine().forget(uint64_t(at), size); }
EXPORT void WINAPI BTCpuFlushInstructionCacheHeavy(const void* at, SIZE_T size) { forgetCode(at, size); }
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
EXPORT void WINAPI BTCpuNotifyMemoryProtect(void* at, SIZE_T size, ULONG, BOOL after, NTSTATUS) { protecting(at, size, after); }
EXPORT void WINAPI BTCpuNotifyReadFile(HANDLE, void* at, SIZE_T size, BOOL after, NTSTATUS) { if (!after) changed(at, size); }
