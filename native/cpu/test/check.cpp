// Runs the same pieces and programs through the translator and compares.
// Usage: check 32|64 CASES PROGRAM RESULTS
#include <signal.h>
#include <sys/time.h>
#include <sys/auxv.h>
#include <ucontext.h>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#include <unistd.h>

#include "../src/cpu.h"
#include "../src/kept.h"
#include "../src/system.h"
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

cpu::Book* book = nullptr;  // what is kept of the program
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

void showVector(const uint8_t* v) {
    for (int n = 15; n >= 0; n--) printf(n % 4 == 3 ? " %02x" : "%02x", v[n]);
}

template <class Bits, class Number> bool alikeAs(const Case& c, const uint8_t* a, const uint8_t* b) {
    for (size_t n = 0; n < 16; n += sizeof(Bits)) {
        Bits x, y;
        memcpy(&x, a + n, sizeof(Bits));
        memcpy(&y, b + n, sizeof(Bits));
        if (x == y || (isNan(x) && isNan(y))) continue;
        // Asked to take the tiniest numbers for zero, x86 does so in minima and maxima too, while
        // here they come through whole. The next instruction that computes makes a zero of them.
        constexpr Bits SIGN = Bits(1) << (sizeof(Bits) * 8 - 1), TINY = sizeof(Bits) == 4 ? Bits(0x7F800000) : Bits(0x7FF0000000000000);
        if (c.control & 0x40 && !(y & ~SIGN) && !(x & TINY)) continue;
        Number p, q;
        memcpy(&p, &x, sizeof(p));
        memcpy(&q, &y, sizeof(q));
        const Number distance = p > q ? p - q : q - p, size = q < 0 ? -q : q;
        if (!c.rough || !(distance <= size / 512)) return false;
    }
    return true;
}

bool alike(const Case& c, const uint8_t* a, const uint8_t* b) {
    if (c.resultLane == 4) return alikeAs<uint32_t, float>(c, a, b);
    if (c.resultLane == 8) return alikeAs<uint64_t, double>(c, a, b);
    return memcmp(a, b, 16) == 0;
}

uint32_t samples[8192];
uint64_t sampledFrom;

void sample(int, siginfo_t*, void* context) {
    const uint64_t at = (static_cast<ucontext_t*>(context)->uc_mcontext.pc - sampledFrom) / 4;
    if (at < std::size(samples)) samples[at]++;
}

constexpr uint64_t FINISH = CODE - 16;

void prepare(cpu::State& state, uint32_t which, bool wide) {
    uint64_t stack = PROGRAM_STACK;
    state.gpr[7] = which;
    if (!wide) {
        *reinterpret_cast<uint32_t*>(stack -= 4) = which;
        *reinterpret_cast<uint32_t*>(stack -= 4) = uint32_t(FINISH);
    } else {
        *reinterpret_cast<uint64_t*>(stack -= 8) = FINISH;
    }
    state.gpr[4] = stack;
    state.pc = CODE;
}

const char* const NAMES[16] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};

// Runs all programs through one machine, with what the file has.
bool runKept(const cpu::Options& options, bool wide, const uint32_t* expected, const char* name, std::vector<uint64_t>& file, cpu::Counts& counts) {
    cpu::Machine runner(options);
    cpu::Book pages(CODE, CODE_SIZE);
    const size_t good = pages.open(reinterpret_cast<const uint8_t*>(file.data()), file.size() * 8);
    book = &pages;
    current = &runner;
    bool right = true;
    const double start = now();
    for (uint32_t which = 0; which < PROGRAMS; which++) {
        cpu::State state;
        prepare(state, which, wide);
        right &= runner.run(state, FINISH) == cpu::Stop::Finished && uint32_t(state.gpr[0]) == expected[which];
        // In several batches, as it is with real programs.
        if (which % 4 != 3 && which + 1 < PROGRAMS) continue;
        const std::vector<uint64_t> batch = cpu::Book::batch(runner.takeKept(pages), {});
        file.insert(file.end(), batch.begin(), batch.end());
    }
    counts = runner.counts();
    printf("%s kept code, %s: %llu stretches translated, %llu recalled, %zu bytes of the file were good, now %zu, %.2f ms\n", right ? "right" : "WRONG", name,
        (unsigned long long)counts.blocks, (unsigned long long)counts.recalled, good, file.size() * 8, now() - start);
    book = nullptr;
    current = nullptr;
    return right;
}

bool keeping(const cpu::Options& options, bool wide, const uint32_t* expected) {
    std::vector<uint64_t> file;
    cpu::Counts first, second, third;
    bool good = runKept(options, wide, expected, "new", file, first);
    const std::vector<uint64_t> whole = file;
    good &= runKept(options, wide, expected, "again", file, second);
    // Few are not worth keeping.
    if (first.recalled || second.blocks > first.blocks / 10 || second.recalled + second.blocks < first.blocks || file.size() != whole.size()) {
        printf("WRONG number of them\n");
        good = false;
    }
    // A file that was damaged may be of less use, but does no harm.
    for (size_t step : {7, 101, 1009}) {
        file = whole;
        for (size_t n = step; n < file.size(); n += step) file[n] ^= 1ull << n % 64;
        good &= runKept(options, wide, expected, "damaged", file, third);
        file.assign(whole.begin(), whole.end() - ptrdiff_t(step));
        good &= runKept(options, wide, expected, "cut short", file, third);
    }
    // Code that is another than it was.
    file = whole;
    auto* const code = reinterpret_cast<uint8_t*>(CODE);
    const std::vector<uint8_t> before(code, code + 0x10000);
    for (size_t n = 0; n < before.size(); n++) if (before[n] == 0xC3) code[n] = 0xCC;
    {
        cpu::Machine runner(options);
        cpu::Book pages(CODE, CODE_SIZE);
        pages.open(reinterpret_cast<const uint8_t*>(file.data()), file.size() * 8);
        book = &pages;
        cpu::State state;
        prepare(state, 2, wide);
        const cpu::Stop stop = runner.run(state, FINISH);
        printf("%s changed code\n", stop == cpu::Stop::Finished ? "WRONG" : "right");
        good &= stop != cpu::Stop::Finished;
        book = nullptr;
    }
    memcpy(code, before.data(), before.size());
    return good;
}

// A library lies somewhere else the next time.
bool moved(const cpu::Options& options, bool wide) {
    // A loop that is called twice: 5 and all from 1 to 10, and then all from 1 to 3.
    const uint8_t code[] = {0xB8, 5, 0, 0, 0, 0xB9, 10, 0, 0, 0, 0xE8, 7, 0, 0, 0, 0xE8, 2, 0, 0, 0, 0xC3, 0x90,
        0x01, 0xC8, 0xFF, 0xC9, 0x75, 0xFA, 0xB9, 3, 0, 0, 0, 0xC3};
    std::vector<uint64_t> file;
    bool good = true;
    for (const uint64_t at : {CODE + 0x400000, CODE + 0x512340, CODE + 0x3F0010}) {
        memcpy(reinterpret_cast<void*>(at), code, sizeof(code));
        cpu::Machine runner(options);
        cpu::Book pages(at, 0x1000);
        pages.open(reinterpret_cast<const uint8_t*>(file.data()), file.size() * 8);
        book = &pages;
        current = &runner;
        cpu::State state;
        prepare(state, 0, wide);
        state.pc = at;
        const cpu::Stop stop = runner.run(state, FINISH);
        const cpu::Counts counts = runner.counts();
        const bool fine = stop == cpu::Stop::Finished && uint32_t(state.gpr[0]) == 66 && (file.empty() || !counts.blocks);
        printf("%s moved code: gave %u, %llu stretches translated, %llu recalled\n", fine ? "right" : "WRONG", uint32_t(state.gpr[0]),
            (unsigned long long)counts.blocks, (unsigned long long)counts.recalled);
        good &= fine;
        if (file.empty()) file = cpu::Book::batch(runner.takeKept(pages), {});
        memset(reinterpret_cast<void*>(at), 0xCC, sizeof(code));
        book = nullptr;
        current = nullptr;
    }
    return good;
}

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
    const bool hasNewer = getauxval(AT_HWCAP) >> 15 & 1;  // the loads of ARMv8.3
    void* table = nullptr;
    uint32_t wrong = 0;

    Maker maker(SEED, wide);
    for (uint32_t n = 0; n < cases; n++) {
        const Case c = maker.make();
        Result right;
        VectorResult rightVectors;
        if (fread(&right, sizeof(right), 1, in) != 1) return 2;
        if (c.vectors && fread(&rightVectors, sizeof(rightVectors), 1, in) != 1) return 2;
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
            options.newer = hasNewer && n / 2000 % 4 == 0;
            options.fences = n / 2000 % 8 == 2;
            options.keeps = n / 2000 % 3 == 1;
            machine = std::make_unique<cpu::Machine>(options);
            if (!machine->ready()) return 2;
            table = nullptr;
            current = machine.get();
        }
        memcpy(reinterpret_cast<void*>(CODE), c.code.data(), c.code.size());
        *reinterpret_cast<uint8_t*>(CODE + c.code.size()) = 0xCC;
        fillData(c);
        cpu::State state;
        memcpy(state.gpr, c.gpr, sizeof(state.gpr));
        state.setFlags(c.flags);
        memcpy(state.vector, c.vector, sizeof(state.vector));
        memcpy(state.media, c.mediaValue, sizeof(state.media));
        memcpy(state.upper, c.upper, sizeof(state.upper));
        state.setVectorControl(c.control);
        state.control = 0x27F;
        state.pc = CODE;
        state.table = table;
        const cpu::Stop stop = machine->run(state, 0);
        table = state.table;
        machine->forget(CODE, c.code.size() + 1);

        const uint64_t compared = 0xCD5 & ~uint64_t(c.undefined);
        const uint64_t flags = (state.flags() ^ right.flags) & compared;
        const bool registers = memcmp(state.gpr, right.gpr, sizeof(right.gpr)) == 0;
        const bool memory = c.rough || sumData(c.lane) == right.memory;
        uint32_t vectors = 0;
        for (int r = 0; r < (wide ? 16 : 8) && c.vectors; r++) if (!alike(c, state.vector[r], rightVectors.vector[r])) vectors |= 1u << r;
        uint32_t uppers = 0;
        for (int r = 0; r < (wide ? 16 : 8) && c.vectors; r++) if (!alike(c, state.upper[r], rightVectors.upper[r])) uppers |= 1u << r;
        const bool media = !c.media || memcmp(state.media, rightVectors.media, sizeof(state.media)) == 0;
        if (stop == cpu::Stop::Breakpoint && !flags && registers && memory && !vectors && !uppers && media) continue;
        if (wrong++ >= 20) continue;
        printf("case %u is wrong: stopped with %u at %llx\n", n, uint32_t(stop), (unsigned long long)state.pc);
        show(c);
        for (int r = 0; r < 16; r++) {
            if (state.gpr[r] == right.gpr[r]) continue;
            printf("    %s was %llx, is %llx, should be %llx\n", NAMES[r], (unsigned long long)c.gpr[r],
                (unsigned long long)state.gpr[r], (unsigned long long)right.gpr[r]);
        }
        if (flags) printf("    flags were %x, are %x, should be %llx, differ in %llx\n", c.flags, state.flags(), (unsigned long long)right.flags, (unsigned long long)flags);
        for (int r = 0; r < 16; r++) {
            if (!(vectors >> r & 1)) continue;
            printf("    xmm%d was", r);
            showVector(c.vector[r]);
            printf(", is");
            showVector(state.vector[r]);
            printf(", should be");
            showVector(rightVectors.vector[r]);
            printf("\n");
        }
        for (int r = 0; r < 16; r++) {
            if (!(uppers >> r & 1)) continue;
            printf("    upper%d was", r);
            showVector(c.upper[r]);
            printf(", is");
            showVector(state.upper[r]);
            printf(", should be");
            showVector(rightVectors.upper[r]);
            printf("\n");
        }
        for (int r = 0; r < 8 && !media; r++) {
            if (state.media[r] == rightVectors.media[r]) continue;
            printf("    mm%d was %016llx, is %016llx, should be %016llx\n", r, (unsigned long long)c.mediaValue[r], (unsigned long long)state.media[r], (unsigned long long)rightVectors.media[r]);
        }
        if (c.control != 0x1F80) printf("    control %x\n", c.control);
        if (!memory) printf("    memory differs\n");
    }
    printf("%u of %u cases are wrong, %u loads and stores were replaced\n", wrong, cases, replaced);

    if (!loadProgram(arguments[3])) return 2;
    uint32_t expected[PROGRAMS];
    if (fread(expected, sizeof(expected), 1, in) != 1) return 2;
    printf("fences are %s than ordered loads, %s than newer ones\n", cpu::system::fencesAreFaster(false) ? "faster" : "no faster",
        !hasNewer ? "unlike" : cpu::system::fencesAreFaster(true) ? "faster" : "no faster");
    options.keeps = false;
    // What became of one program, to be read.
    for (uint32_t which = 0; which < PROGRAMS; which++) {
        options.strict = true;
        options.newer = false;
        cpu::Machine runner(options);
        cpu::State state;
        prepare(state, which, wide);
        current = &runner;
        runner.run(state, FINISH);
        // Where the time goes, for those with fractions.
        if (which >= WHOLE_PROGRAMS) {
            for (uint32_t& n : samples) n = 0;
            sampledFrom = uint64_t(runner.counts().code);
            struct sigaction action = {};
            action.sa_sigaction = sample;
            action.sa_flags = SA_SIGINFO | SA_RESTART;
            sigaction(SIGPROF, &action, nullptr);
            itimerval every = {{0, 1000}, {0, 1000}};
            setitimer(ITIMER_PROF, &every, nullptr);
            for (const double until = now() + 1500; now() < until;) {
                cpu::State again;
                prepare(again, which, wide);
                again.table = state.table;
                runner.run(again, FINISH);
            }
            every = {};
            setitimer(ITIMER_PROF, &every, nullptr);
            printf("program %u spends its time at", which);
            for (int n = 0; n < 14; n++) {
                uint32_t* const most = std::max_element(samples, std::end(samples));
                if (!*most) break;
                printf(" %x:%u", uint32_t(most - samples) * 4, *most);
                *most = 0;
            }
            printf("\n");
        }
        const std::string name = "written" + std::to_string(which) + ".bin";
        if (FILE* out = fopen(name.c_str(), "wb")) {
            fwrite(runner.counts().code, 4, runner.counts().words + 400, out);
            fclose(out);
        }
    }
    for (const std::string way : {"ordered", "newer", "fenced", "loose", "crowded"}) {
        if (way == "newer" && !hasNewer) continue;
        options.strict = way != "loose";
        options.newer = way == "newer";
        options.fences = way == "fenced";
        // Here the room for code is too small for even one program at once.
        options.room = way == "crowded" ? 8 << 10 : 128 << 20;
        cpu::Machine runner(options);
        if (!runner.ready()) return 2;
        current = &runner;
        double learning = 0;
        for (uint32_t which = 0; which < PROGRAMS; which++) {
            cpu::State state;
            prepare(state, which, wide);
            const double start = now();
            const cpu::Stop stop = runner.run(state, FINISH);
            const double first = now() - start;
            cpu::State second;
            prepare(second, which, wide);
            second.table = state.table;
            const double startAgain = now();
            const uint64_t entries = runner.counts().entries;
            runner.run(second, FINISH);
            const double translated = now() - startAgain;
            const uint64_t left = runner.counts().entries - entries;
            learning += first - translated;
            const double startNative = now();
            const uint32_t own = run(which);
            const double native = now() - startNative;
            const bool good = stop == cpu::Stop::Finished && uint32_t(state.gpr[0]) == expected[which] && (which >= WHOLE_PROGRAMS || own == expected[which]) &&
                uint32_t(second.gpr[0]) == expected[which];
            printf("%s program %u, %s memory: %.2f ms, compiled for this processor %.2f ms, started %llu times\n", good ? "right" : "WRONG",
                which, way.c_str(), translated, native, (unsigned long long)left);
            if (good) continue;
            wrong++;
            printf("    stopped with %u at %llx, gave %08x, should be %08x\n", uint32_t(stop), (unsigned long long)state.pc,
                uint32_t(state.gpr[0]), expected[which]);
        }
        const cpu::Counts counts = runner.counts();
        printf("%llu stretches, %llu instructions became %llu, which took %.2f ms\n", (unsigned long long)counts.blocks,
            (unsigned long long)counts.instructions, (unsigned long long)counts.words, learning);
    }
    options.strict = true;
    options.newer = options.fences = false;
    options.keeps = true;
    options.room = 128 << 20;
    options.book = [](void*, uint64_t pc) { return book && book->holds(pc) ? book : nullptr; };
    wrong += !keeping(options, wide, expected);
    wrong += !moved(options, wide);
    return wrong ? 1 : 0;
}
