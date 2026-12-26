// Runs 64-bit programs for Wine. There, code for x86 and code for ARM live in one process and call
// each other: Windows itself is ARM code that keeps its registers where x86 code expects them
// (ARM64EC). Wine calls the functions below, and the compiler's own glue comes here for every step
// from ARM code to x86 code.
//
// x86 code runs while the processor's stack is one made for the translator, and that stack starts
// anew every time, so nothing may be kept on it while ARM code runs.
//
// While a thread is in here, the program's registers are where nobody looks for them: a garbage collector
// that stops the thread would take for garbage what only a register still leads to. So Windows is given a
// doorbell for that time. It rings instead of stopping the thread, and that stops by itself as soon as
// everything is back in its place. In translated code all registers but the stack's are in theirs anyway.
#include <cstring>

#include "../uneven.h"
#include "common.h"

namespace cpu {

namespace {

// Asks Windows to do what the program's SYSCALL is meant to do.
constexpr NTSTATUS SYSCALL_FROM_PROGRAM = 0x40000039;

// What Windows keeps for each thread about the program's side.
struct Area {
    uint8_t simulating, inCallback;
    uint64_t stackBase, stackLimit;
    CONTEXT* context;
    uint32_t* doorbell;  // only there while the program's registers are not in the processor's
    uint64_t unused;
    State* state;  // the first of four places left to us
};
static_assert(offsetof(Area, state) == 0x30 && offsetof(Area, stackBase) == 8 && offsetof(Area, context) == 0x18);
Area& area() { return **reinterpret_cast<Area**>(nt::thread() + 0x1788); }

// A map with one bit for each page: whether its code is for ARM.
bool isForeign(void*, uint64_t pc) {
    if (pc >> 47) return false;
    const auto* process = *reinterpret_cast<uint8_t**>(nt::thread() + 0x60);
    const auto* map = *reinterpret_cast<const uint64_t* const*>(process + 0x368);
    return map[pc >> 18] >> (pc >> 12 & 63) & 1;
}

void store(const State& state, CONTEXT& c) {
    c = {};
    c.ContextFlags = CONTEXT_FULL | CONTEXT_SEGMENTS;
    c.SegCs = 0x33;
    c.SegDs = c.SegEs = c.SegSs = c.SegGs = 0x2B;
    c.SegFs = 0x53;
    c.EFlags = state.flags();
    c.MxCsr = state.vectorControl;
    memcpy(&c.Rax, state.gpr, sizeof(state.gpr));
    c.Rip = state.pc;
    state.saveFloat(reinterpret_cast<uint8_t*>(&c.FltSave));
}

void load(State& state, const CONTEXT& c) {
    memcpy(state.gpr, &c.Rax, sizeof(state.gpr));
    state.pc = c.Rip;
    state.setFlags(c.EFlags);
    state.loadFloat(reinterpret_cast<const uint8_t*>(&c.FltSave));
}

// Hands the program over to Windows, which goes on from the program's own stack.
[[noreturn]] void raise(State& state, EXCEPTION_RECORD& record) {
    alignas(16) CONTEXT context;
    store(state, context);
    area().inCallback = 0;
    area().simulating = 0;
    const NTSTATUS status = NtRaiseException(&record, &context, TRUE);
    NtTerminateProcess(nt::PROCESS, status);
    __builtin_trap();
}

[[noreturn]] void raise(State& state, NTSTATUS code, uint32_t count = 0, uint64_t first = 0, uint64_t second = 0) {
    EXCEPTION_RECORD record = {};
    record.ExceptionCode = DWORD(code);
    record.ExceptionAddress = reinterpret_cast<void*>(state.pc);
    record.NumberParameters = count;
    record.ExceptionInformation[0] = first;
    record.ExceptionInformation[1] = second;
    raise(state, record);
}

// Lets others stop this thread, now that it is asked for, with the program's registers for everybody to
// see. Whoever goes on after that comes back here by a way that keeps all else as the state has it.
extern "C" char goOnWithProgram[];
[[noreturn]] void standStill(State& state) {
    alignas(16) CONTEXT context;
    store(state, context);
    // Not the program's way to round, but the one that this code here needs.
    context.MxCsr = 0x1F80;
    auto& place = reinterpret_cast<ARM64EC_NT_CONTEXT&>(context);
    place.X9 = state.pc;
    place.Pc = uint64_t(goOnWithProgram);
    area().inCallback = 0;
    area().simulating = 0;
    NtContinue(&context, FALSE);
    __builtin_trap();
}

void stopped(State& state, Stop stop) {
    switch (stop) {
        case Stop::Asked: standStill(state);
        case Stop::Syscall: raise(state, SYSCALL_FROM_PROGRAM);
        case Stop::DivideError: raise(state, STATUS_INTEGER_DIVIDE_BY_ZERO);
        case Stop::Breakpoint:
            state.pc--;
            raise(state, STATUS_BREAKPOINT, 1);
        case Stop::Interrupt:
            switch (state.argument[0]) {
                case 0x2E: raise(state, SYSCALL_FROM_PROGRAM);
                case 0x29: {
                    state.pc -= 2;
                    EXCEPTION_RECORD record = {};
                    record.ExceptionCode = DWORD(STATUS_STACK_BUFFER_OVERRUN);
                    record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
                    record.ExceptionAddress = reinterpret_cast<void*>(state.pc);
                    record.NumberParameters = 1;
                    record.ExceptionInformation[0] = state.gpr[1];
                    raise(state, record);
                }
                case 0x2C: raise(state, STATUS_ASSERTION_FAILURE);
                case 0x2D: raise(state, STATUS_BREAKPOINT, 1, state.gpr[0]);
                default:
                    state.pc -= 2;
                    raise(state, STATUS_ACCESS_VIOLATION, 2, 0, ~0ull);
            }
        case Stop::Trap: {
            uint8_t byte = 0;
            pages().read(state.pc, &byte, 1);
            raise(state, byte == 0x0F ? STATUS_ILLEGAL_INSTRUCTION : STATUS_PRIVILEGED_INSTRUCTION);
        }
        case Stop::Full:
            nt::say("cpu: no room for more code at", state.pc);
            NtTerminateProcess(nt::PROCESS, STATUS_NO_MEMORY);
            break;
        default: {
            uint8_t byte;
            if (!pages().read(state.pc, &byte, 1)) raise(state, STATUS_ACCESS_VIOLATION, 2, 8, state.pc);
            complain(state.pc);
            raise(state, STATUS_ILLEGAL_INSTRUCTION);
        }
    }
}

}  // namespace

// Runs x86 code until it comes to code for ARM. Gives back where to go in that code. `again` tells
// that the program ran already and something came up that needs more than translated code can do.
extern "C" __attribute__((used)) uint64_t runUntilForeign(State* state, uint32_t again) {
    const Stop stop = again ? machine().goOn(*state) : machine().run(*state, ~0ull);
    if (stop != Stop::Foreign) stopped(*state, stop);

    // The only calls of this form are those of the compiler's glue to us, so this is a return.
    const uint64_t to = state->pc;
    constexpr uint32_t CALL_BY_X16 = 0xD63F0200;
    if (reinterpret_cast<const uint32_t*>(to)[-1] == CALL_BY_X16) {
        state->address = 0;
        return to;
    }
    // Otherwise a call. Each function has its glue for that noted right before its start.
    state->address = 1;
    return to + uint64_t(int64_t(reinterpret_cast<const int32_t*>(to)[-1] & ~3));
}

// Goes on with the program from what the state says. Never comes back.
extern "C" __attribute__((naked)) void resumeProgram(State*) {
    asm("mov x17, x0\n\tldr x16, [x18, #0x1788]\n\tb enterProgram");
}

static_assert(offsetof(State, gpr) == 0 && offsetof(State, pc) == 0x80 && offsetof(State, address) == 0x88);
static_assert(offsetof(State, vector) == 0x130 && offsetof(State, table) == 0xC0 && offsetof(State, frame) == 0xC8);
static_assert(offsetof(State, rounding) == 0x118 && offsetof(State, top) == 0x108 && offsetof(State, returns) == 0x3A0);
static_assert(offsetof(State, bell) == 0x3A8 && offsetof(Area, doorbell) == 0x20);

asm(R"(
    .text
    .balign 16
    // A jump by way of a pointer. The program's return address goes where x86 code looks for it.
    .globl DispatchJump
DispatchJump:
    // From ARM code to x86 code: x9 tells where to, x30 where from.
    .globl ExitToX64
ExitToX64:
    str x30, [sp, #-8]!
    b 4f

    // The end of a call that x86 code made.
    .globl RetToEntryThunk
RetToEntryThunk:
    mov x9, x30

    // Mostly the code was translated before, and nothing but the stack has to change places.
4:  ldr x16, [x18, #0x1788]
    ldr x17, [x16, #0x30]
    str xzr, [x16, #0x20]
    ldr w10, [x17, #0x3A8]
    cbnz w10, 1f
    ldr x10, [x17, #0xC0]
    ldr w11, [x17, #0x108]
    cbz x10, 1f
    cbnz w11, 1f
    and x11, x9, #0x1FFF
    add x10, x10, x11, lsl #4
    ldp x11, x12, [x10]
    cmp x11, x9
    b.ne 1f
    // If this comes back from a call that x86 code noted down, that is over now.
    ldr x7, [x17, #0x3A0]
    ldr x11, [x7]
    eor x11, x11, x9
    lsl x11, x11, #16
    add x10, x7, #16
    cmp x11, #0
    csel x7, x10, x7, eq
    mov x23, sp
    ldr x10, [x16, #8]
    and x10, x10, #~15
    sub sp, x10, #176
    adr x11, 5f
    str x11, [sp, #88]
    mov x10, sp
    str x10, [x17, #0xC8]
    mov w10, #0x0101
    strh w10, [x16]
    ldr x10, [x17, #0x118]
    cbz x10, 6f
    msr fpcr, x10
6:  mov x28, x17
    mov x24, #1
    mov x14, xzr
    mov x10, #0x20000000
    msr nzcv, x10
    br x12

    // The translated code came back from there, with the reason in the state.
5:  ldr x16, [x18, #0x1788]
    ldr x17, [x16, #0x30]
    mov w1, #1
    b 7f

    // Straight from translated code to code for ARM at x17. All registers but the stack's are in
    // their places. The numbers of the x87 unit do not outlive a call.
    .globl leaveProgram
leaveProgram:
    str x7, [x28, #0x3A0]
    ldr x16, [x18, #0x1788]
    strh wzr, [x16]
    ldr x10, [x28, #0x118]
    cbz x10, 8f
    msr fpcr, xzr
8:  ldur w16, [x17, #-4]
    mov w10, #0x0200
    movk w10, #0xD63F, lsl #16
    cmp w16, w10
    b.ne 9f
    mov sp, x23
    br x17
9:  mov x9, x17
    and w16, w16, #~3
    add x16, x17, w16, sxtw
    ldr x30, [x23], #8
    mov x4, x23
    and x10, x23, #~15
    mov sp, x10
    br x16

    // Here the program goes on after the thread was stopped by way of the doorbell.
    .globl goOnWithProgram
goOnWithProgram:
    ldr x16, [x18, #0x1788]
    ldr x17, [x16, #0x30]
1:
    stp x8, x0, [x17]
    stp x1, x27, [x17, #0x10]
    mov x10, sp
    stp x10, x29, [x17, #0x20]
    stp x25, x26, [x17, #0x30]
    stp x2, x3, [x17, #0x40]
    stp x4, x5, [x17, #0x50]
    stp x19, x20, [x17, #0x60]
    stp x21, x22, [x17, #0x70]
    str x9, [x17, #0x80]
    add x10, x17, #0x130
    stp q0, q1, [x10]
    stp q2, q3, [x10, #0x20]
    stp q4, q5, [x10, #0x40]
    stp q6, q7, [x10, #0x60]
    stp q8, q9, [x10, #0x80]
    stp q10, q11, [x10, #0xA0]
    stp q12, q13, [x10, #0xC0]
    stp q14, q15, [x10, #0xE0]
    .globl enterProgram
enterProgram:
    add x10, x17, #0x3A8
    str x10, [x16, #0x20]
    // Memory that we ask for ourselves must not come back here as news.
    mov w10, #0x0101
    strh w10, [x16]
    mov w1, wzr
7:  ldr x10, [x16, #8]
    and x10, x10, #~15
    mov sp, x10
    stp x17, xzr, [sp, #-16]!
    mov x0, x17
    bl "#runUntilForeign"
    ldr x17, [sp]
    add x10, x17, #0x130
    ldp q0, q1, [x10]
    ldp q2, q3, [x10, #0x20]
    ldp q4, q5, [x10, #0x40]
    ldp q6, q7, [x10, #0x60]
    ldp q8, q9, [x10, #0x80]
    ldp q10, q11, [x10, #0xA0]
    ldp q12, q13, [x10, #0xC0]
    ldp q14, q15, [x10, #0xE0]
    mov x16, x0
    ldp x8, x0, [x17]
    ldp x1, x27, [x17, #0x10]
    ldp x10, x29, [x17, #0x20]
    ldp x25, x26, [x17, #0x30]
    ldp x2, x3, [x17, #0x40]
    ldp x4, x5, [x17, #0x50]
    ldp x19, x20, [x17, #0x60]
    ldp x21, x22, [x17, #0x70]
    ldp x9, x11, [x17, #0x80]
    // Nothing of the program is missing any more. If somebody rang before that, all this has to wait.
    ldr x12, [x18, #0x1788]
    str xzr, [x12, #0x20]
    ldr w13, [x17, #0x3A8]
    cbnz w13, 2f
    strh wzr, [x12]
    cbnz x11, 3f
    mov sp, x10
    br x16
    // The glue takes the arguments left on the stack by way of x4.
3:  ldr x30, [x10], #8
    mov x4, x10
    and x10, x10, #~15
    mov sp, x10
    br x16
2:  mov x16, x12
    b enterProgram
)");

}  // namespace cpu

using namespace cpu;

#define EXPORT extern "C"

extern "C" char leaveProgram[];

EXPORT NTSTATUS WINAPI ProcessInit() { return begin(true, isForeign, leaveProgram) ? STATUS_SUCCESS : STATUS_NO_MEMORY; }
EXPORT void WINAPI ProcessTerm(HANDLE, BOOL, NTSTATUS) {}

EXPORT NTSTATUS WINAPI ThreadInit() {
    auto* const state = new State;
    state->segment[1] = uint64_t(nt::thread());
    state->control = 0x27F;
    state->listens = &area().doorbell;
    area().state = state;
    return STATUS_SUCCESS;
}

EXPORT NTSTATUS WINAPI ThreadTerm(HANDLE thread, LONG) {
    if (thread != nt::THREAD || !area().state) return STATUS_SUCCESS;
    area().doorbell = nullptr;
    machine().forgetThread(*area().state);
    delete area().state;
    area().state = nullptr;
    return STATUS_SUCCESS;
}

EXPORT void WINAPI BeginSimulation() {
    State& state = *area().state;
    load(state, *area().context);
    resumeProgram(&state);
}

// Windows' own code asked for something at an odd address, on behalf of the program. The place of
// each register is that of code for ARM that lives beside x86 code.
static bool doForWindows(State& state, CONTEXT& to, const ARM64_NT_CONTEXT& native) {
    auto& c = reinterpret_cast<ARM64EC_NT_CONTEXT&>(to);
    uint64_t x[32];
    memcpy(x, native.X, 31 * 8);
    x[31] = native.Sp;
    const int changed = doUneven(state, *reinterpret_cast<const uint32_t*>(native.Pc), x);
    if (changed == NOT_DONE) return false;
    if (changed != NOTHING_CHANGED) {
        decltype(c.X0)* const places[31] = {&c.X0, &c.X1, &c.X2, &c.X3, &c.X4, &c.X5, &c.X6, &c.X7, &c.X8, &c.X9, &c.X10, &c.X11, &c.X12,
            nullptr, nullptr, &c.X15, nullptr, nullptr, nullptr, &c.X19, &c.X20, &c.X21, &c.X22, nullptr, nullptr, &c.X25, &c.X26, &c.X27,
            nullptr, &c.Fp, &c.Lr};
        if (!places[changed]) return false;
        *places[changed] = x[changed];
    }
    c.Pc += 4;
    return true;
}

// Something stopped the thread. If that was inside the program, the program's own state goes to
// Windows in place of the processor's.
EXPORT void WINAPI ResetToConsistentState(EXCEPTION_RECORD* record, CONTEXT* context, ARM64_NT_CONTEXT* native) {
    State* const own = area().state;
    const bool failed = record->ExceptionCode == DWORD(STATUS_ACCESS_VIOLATION) && record->NumberParameters >= 2;
    const uint64_t address = failed ? record->ExceptionInformation[1] : 0;
    const bool simulating = area().inCallback;
    uint32_t* const doorbell = area().doorbell;
    if (own) area().doorbell = &own->bell;
    area().inCallback = 1;
    const bool mended = record->ExceptionCode == DWORD(STATUS_DATATYPE_MISALIGNMENT) && machine().unaligned(reinterpret_cast<void*>(native->Pc));
    const bool changesCode = failed && record->ExceptionInformation[0] == 1 && release(address);

    Registers registers;
    memcpy(registers.x, native->X, sizeof(registers.x));
    registers.sp = native->Sp;
    registers.pc = native->Pc;
    registers.nzcv = native->Cpsr & 0xF0000000;
    memcpy(registers.v, native->V, sizeof(registers.v));
    const bool inside = own && (own->helping || machine().holds(reinterpret_cast<void*>(native->Pc))) && machine().capture(*own, registers);
    if (!inside) {
        area().inCallback = simulating;
        // Windows itself lets the thread stand still if somebody rang.
        area().doorbell = doorbell;
        if (own && own->bell) area().doorbell = &own->bell;
        if (own && record->ExceptionCode == DWORD(STATUS_DATATYPE_MISALIGNMENT) && doForWindows(*own, *context, *native)) NtContinue(context, FALSE);
        // Code for ARM keeps nothing in the registers that this way of going on loses.
        if (changesCode) NtContinue(context, FALSE);
        return;
    }
    own->helping = 0;
    if (mended || changesCode) {
        // The instruction runs again from its start. If it is close to where it writes it does so alone, for
        // what follows may be new already, and reading that before would keep the page from being written.
        own->once = changesCode && (address >> 12) - (own->pc >> 12) <= 1;
        resumeProgram(own);
    }
    record->ExceptionAddress = reinterpret_cast<void*>(own->pc);
    raise(*own, *record);
}

EXPORT BOOLEAN WINAPI BTCpu64IsProcessorFeaturePresent(UINT feature) { return hasFeature(feature); }
EXPORT void WINAPI UpdateProcessorInformation(void* information) { describe(information, PROCESSOR_ARCHITECTURE_AMD64); }

// ---- News about memory ----

EXPORT void WINAPI BTCpu64FlushInstructionCache(const void* at, SIZE_T size) { machine().forget(uint64_t(at), size); }
EXPORT void WINAPI FlushInstructionCacheHeavy(const void* at, SIZE_T size) { forgetCode(at, size); }
EXPORT void WINAPI BTCpu64NotifyMemoryDirty(void* at, SIZE_T size) { changed(at, size); }
EXPORT NTSTATUS WINAPI NotifyMapViewOfSection(void*, void* at, void*, SIZE_T size, ULONG, ULONG) {
    changed(at, size);
    return STATUS_SUCCESS;
}
EXPORT void WINAPI NotifyUnmapViewOfSection(void* at, BOOL after, NTSTATUS) { if (!after) allChanged(at); }
EXPORT void WINAPI NotifyMemoryAlloc(void* at, SIZE_T size, ULONG, ULONG, BOOL after, NTSTATUS status) {
    if (after && !status) changed(at, size);
}
EXPORT void WINAPI NotifyMemoryFree(void* at, SIZE_T size, ULONG, BOOL after, NTSTATUS) {
    if (after) return;
    if (size) changed(at, size);
    else allChanged(at);
}
EXPORT void WINAPI NotifyMemoryProtect(void* at, SIZE_T size, ULONG, BOOL after, NTSTATUS) { protecting(at, size, after); }
EXPORT void WINAPI BTCpu64NotifyReadFile(HANDLE, void* at, SIZE_T size, BOOL after, NTSTATUS) { if (!after) changed(at, size); }
