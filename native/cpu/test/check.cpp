// Runs the same pieces and programs through the translator and compares.
// Usage: check 32|64 CASES PROGRAM RESULTS
#include <signal.h>
#include <ucontext.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <unistd.h>

#include "../src/cpu.h"
#include "cases.h"
#include "results.h"

extern "C" uint32_t run(uint32_t which);  // the programs again, compiled for this processor

using namespace test;

namespace {

size_t readCode(void*, uint64_t from, uint8_t* to, size_t count) {
    if (from < CODE || from >= CODE + CODE_SIZE) return 0;
    if (count > CODE + CODE_SIZE - from) count = size_t(CODE + CODE_SIZE - from);
    memcpy(to, reinterpret_cast<const void*>(from), count);
    return count;
}

cpu::Machine* current = nullptr;
uint32_t replaced = 0;

void stopped(int signal, siginfo_t*, void* context) {
    auto& machine = static_cast<ucontext_t*>(context)->uc_mcontext;
    void* const at = reinterpret_cast<void*>(machine.pc);
    if (signal == SIGBUS && current && current->holds(at) && current->unaligned(at)) {
        replaced++;
        return;
    }
    printf("signal %d at %llx, instruction %08x of %llx\n", signal, (unsigned long long)machine.pc, *static_cast<uint32_t*>(at),
        current && current->holds(at) ? (unsigned long long)current->instructionAt(at) : 0ull);
    fflush(stdout);
    _exit(3);
}

double now() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void show(const Case& c) {
    printf("    code");
    for (const uint8_t byte : c.code) printf(" %02x", byte);
    printf("\n");
}

const char* const NAMES[16] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};

}  // namespace

int main(int count, char** arguments) {
    if (count != 5) return 2;
    setvbuf(stdout, nullptr, _IOLBF, 0);
    struct sigaction action = {};
    action.sa_sigaction = stopped;
    action.sa_flags = SA_SIGINFO;
    for (const int signal : {SIGBUS, SIGSEGV, SIGILL}) sigaction(signal, &action, nullptr);
    const bool wide = atoi(arguments[1]) == 64;
    const uint32_t cases = uint32_t(atoi(arguments[2]));
    FILE* in = fopen(arguments[4], "rb");
    if (!in || !mapMemory()) return 2;

    cpu::Options options;
    options.wide = wide;
    options.read = readCode;
    std::unique_ptr<cpu::Machine> machine;
    void* table = nullptr;
    uint32_t wrong = 0;

    Maker maker(SEED, wide);
    for (uint32_t n = 0; n < cases; n++) {
        const Case c = maker.make();
        Result right;
        if (fread(&right, sizeof(right), 1, in) != 1) return 2;
        if (!c.known) {
            if (wrong++ < 20) {
                printf("case %u has an instruction that is not known\n", n);
                show(c);
            }
            continue;
        }
        // Now and then a new start, also with the other way to treat memory.
        if (n % 2000 == 0) {
            options.strict = n / 2000 % 2 == 0;
            machine = std::make_unique<cpu::Machine>(options);
            if (!machine->ready()) return 2;
            table = nullptr;
            current = machine.get();
        }
        memcpy(reinterpret_cast<void*>(CODE), c.code.data(), c.code.size());
        *reinterpret_cast<uint8_t*>(CODE + c.code.size()) = 0xCC;
        fillData(c.seed);
        cpu::State state;
        memcpy(state.gpr, c.gpr, sizeof(state.gpr));
        state.setFlags(c.flags);
        state.pc = CODE;
        state.table = table;
        const cpu::Stop stop = machine->run(state, 0);
        table = state.table;
        machine->forget(state, CODE, c.code.size() + 1);

        const uint64_t compared = 0xCD5 & ~uint64_t(c.undefined);
        const uint64_t flags = (state.flags() ^ right.flags) & compared;
        const bool registers = memcmp(state.gpr, right.gpr, sizeof(right.gpr)) == 0;
        if (stop == cpu::Stop::Breakpoint && !flags && registers && sumData() == right.memory) continue;
        if (wrong++ >= 20) continue;
        printf("case %u is wrong: stopped with %u at %llx\n", n, uint32_t(stop), (unsigned long long)state.pc);
        show(c);
        for (int r = 0; r < 16; r++) {
            if (state.gpr[r] == right.gpr[r]) continue;
            printf("    %s was %llx, is %llx, should be %llx\n", NAMES[r], (unsigned long long)c.gpr[r],
                (unsigned long long)state.gpr[r], (unsigned long long)right.gpr[r]);
        }
        if (flags) printf("    flags were %x, are %x, should be %llx, differ in %llx\n", c.flags, state.flags(), (unsigned long long)right.flags, (unsigned long long)flags);
        if (sumData() != right.memory) printf("    memory differs\n");
    }
    printf("%u of %u cases are wrong, %u loads and stores were replaced\n", wrong, cases, replaced);

    if (!loadProgram(arguments[3])) return 2;
    uint32_t expected[PROGRAMS];
    if (fread(expected, sizeof(expected), 1, in) != 1) return 2;
    for (const bool strict : {true, false}) {
        options.strict = strict;
        cpu::Machine runner(options);
        if (!runner.ready()) return 2;
        current = &runner;
        for (uint32_t which = 0; which < PROGRAMS; which++) {
            cpu::State state;
            uint64_t stack = PROGRAM_STACK;
            const uint64_t finish = CODE - 16;
            state.gpr[7] = which;
            if (!wide) {
                *reinterpret_cast<uint32_t*>(stack -= 4) = which;
                *reinterpret_cast<uint32_t*>(stack -= 4) = uint32_t(finish);
            } else {
                *reinterpret_cast<uint64_t*>(stack -= 8) = finish;
            }
            state.gpr[4] = stack;
            state.pc = CODE;
            const double start = now();
            const cpu::Stop stop = runner.run(state, finish);
            const double translated = now() - start;
            const uint32_t own = run(which);
            const double native = now() - start - translated;
            const bool good = stop == cpu::Stop::Finished && uint32_t(state.gpr[0]) == expected[which] && own == expected[which];
            printf("%s program %u, %s memory: %.2f ms, compiled for this processor %.2f ms\n", good ? "right" : "WRONG",
                which, strict ? "strict" : "loose", translated, native);
            if (good) continue;
            wrong++;
            printf("    stopped with %u at %llx, gave %08x, should be %08x\n", uint32_t(stop), (unsigned long long)state.pc,
                uint32_t(state.gpr[0]), expected[which]);
        }
        const cpu::Counts counts = runner.counts();
        printf("%llu stretches, %llu instructions became %llu\n", (unsigned long long)counts.blocks,
            (unsigned long long)counts.instructions, (unsigned long long)counts.words);
    }
    return wrong ? 1 : 0;
}
