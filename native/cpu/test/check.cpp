// Runs the same pieces and programs through the translator and compares.
// Usage: check 32|64 CASES PROGRAM RESULTS
#include <signal.h>
#include <sys/time.h>
#include <ucontext.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iterator>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

#include "../src/cpu.h"
#include "../src/system.h"
#include "cases.h"
#include "results.h"

extern "C" uint32_t run(uint32_t which);  // the programs again, compiled for this processor

using namespace test;

namespace {

size_t readCode(void*, uint64_t from, uint8_t* to, size_t count, bool) {
    if (from < CODE || from >= CODE + CODE_SIZE) return 0;
    if (count > CODE + CODE_SIZE - from) count = size_t(CODE + CODE_SIZE - from);
    memcpy(to, reinterpret_cast<const void*>(from), count);
    return count;
}

cpu::Machine* current = nullptr;
uint32_t replaced = 0, caseNumber = 0;
cpu::State* running = nullptr;

void stopped(int signal, siginfo_t* info, void* context) {
    auto& machine = static_cast<ucontext_t*>(context)->uc_mcontext;
    void* const at = reinterpret_cast<void*>(machine.pc);
    if (signal == SIGBUS && current && current->holds(at) && current->unaligned(at)) {
        replaced++;
        return;
    }
    if (signal == SIGALRM) printf("this does not come to an end\n");
    // The place itself may be what is wrong, so nothing is read from there before the rest is told.
    printf("signal %d at %llx for %llx, case %u, x17 %llx, x30 %llx\n", signal, (unsigned long long)machine.pc, (unsigned long long)info->si_addr,
        caseNumber, (unsigned long long)machine.regs[17], (unsigned long long)machine.regs[30]);
    if (running) printf("    last stop %u at %llx, top %u\n", uint32_t(running->stop), (unsigned long long)running->pc, running->top);
    if (signal != SIGALRM && current && current->holds(at)) printf("    instruction %08x of %llx\n", *static_cast<uint32_t*>(at), (unsigned long long)current->instructionAt(at));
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

uint32_t samples[1 << 19];  // for each word of the first part of the room, and of the second
uint32_t samplesElsewhere;
uint64_t sampledFrom;

void sample(int, siginfo_t*, void* context) {
    const uint64_t at = (static_cast<ucontext_t*>(context)->uc_mcontext.pc - sampledFrom) / 4;
    if (at < std::size(samples)) samples[at]++;
    else samplesElsewhere++;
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

// Some threads fill one room for code after the other, while others only go in and out.
bool changesRooms(cpu::Options options) {
    options.strict = true;
    options.loads = cpu::Loads::Acquire;
    options.stores = cpu::Stores::Release;
    options.room = 4 << 20;
    options.often = 10;
    options.apart = true;
    cpu::Machine runner(options);
    if (!runner.ready()) return false;
    current = &runner;
    std::atomic<bool> finish = false;
    std::atomic<uint32_t> wrong = 0, runs = 0;
    const void* const first = runner.counts().code;
    std::atomic<uint32_t> rooms = 0;
    std::vector<std::thread> all;
    for (uint32_t t = 0; t < 6; t++) all.emplace_back([&, t] {
        const bool writes = t < 2;
        const uint64_t at = CODE + 256 * t;
        cpu::State state;
        const void* last = first;
        for (uint32_t n = 0; !finish; n++) {
            if (writes || !n) {
                if (n) runner.forget(at, 6);
                uint8_t code[6] = {0xB8, 0, 0, 0, 0, 0xCC};  // mov eax, n; int3
                memcpy(code + 1, &n, 4);
                memcpy(reinterpret_cast<void*>(at), code, sizeof(code));
            }
            state.pc = at;
            if (runner.run(state, FINISH) != cpu::Stop::Breakpoint || uint32_t(state.gpr[0]) != (writes ? n : 0)) wrong++;
            runs++;
            if (t || n % 64) continue;
            const void* const now = runner.counts().code;
            if (now != last) rooms++;
            last = now;
        }
        runner.forgetThread(state);
    });
    std::this_thread::sleep_for(std::chrono::seconds(2));
    finish = true;
    for (std::thread& t : all) t.join();
    printf("%s: %u rooms for code were filled in %u runs, %u went wrong\n", wrong || rooms < 4 ? "WRONG" : "right", rooms.load(), runs.load(), wrong.load());
    return !wrong && rooms >= 4;
}

cpu::Care watched(void*, uint64_t) { return cpu::Care::Watched; }
cpu::Care loose(void*, uint64_t) { return cpu::Care::Loose; }

// Loops that are translated once more as a whole by another thread, while the program goes on running
// them and now and then changes them.
bool changesLoops(cpu::Options options) {
    options.strict = true;
    options.loads = cpu::Loads::Acquire;
    options.stores = cpu::Stores::Release;
    options.room = 128 << 20;
    options.care = watched;
    options.often = 4;
    options.apart = true;
    constexpr uint32_t LOOPS = 8, TIMES = 2000;
    // mov ecx, 2000; xor eax, eax; again: add eax, NUMBER; test cl, 1; jz over; nop; over: dec ecx; jnz again; int3
    const uint8_t code[] = {0xB9, 0xD0, 0x07, 0, 0, 0x31, 0xC0, 0x83, 0xC0, 1, 0xF6, 0xC1, 1, 0x74, 1, 0x90, 0xFF, 0xC9, 0x75, 0xF3, 0xCC};
    constexpr size_t NUMBER = 9;
    uint64_t wholes = 0, closed = 0, kept = 0;
    std::atomic<uint32_t> wrong = 0;
    for (int round = 0; round < 20; round++) {
        cpu::Machine runner(options);
        if (!runner.ready()) return false;
        current = &runner;
        for (uint32_t n = 0; n < LOOPS; n++) memcpy(reinterpret_cast<void*>(CODE + 64 * n), code, sizeof(code));
        std::atomic<bool> finish = false;
        const auto runs = [&](cpu::State& state, uint32_t loop) {
            state.pc = CODE + 64 * loop;
            return runner.run(state, FINISH) == cpu::Stop::Breakpoint ? uint32_t(state.gpr[0]) : 0;
        };
        std::vector<std::thread> all;
        for (int t = 0; t < 2; t++) all.emplace_back([&] {
            cpu::State state;
            for (uint32_t n = 0; !finish; n++) {
                const uint32_t sum = runs(state, n / 64 % LOOPS);
                if (sum < TIMES || sum > TIMES * 100) wrong++;
            }
            runner.forgetThread(state);
        });
        cpu::State state;
        for (uint32_t n = 0; n < 4000; n++) {
            const uint32_t loop = n / 32 % LOOPS;
            auto* const number = reinterpret_cast<uint8_t*>(CODE + 64 * loop + NUMBER);
            if (n % 8 == 0) runner.forget(CODE + 64 * loop, 64, [&] { if (n % 256 == 0) *number = uint8_t(1 + n / 256 % 100); });
            if (runs(state, loop) != TIMES * *number) wrong++;
        }
        finish = true;
        for (std::thread& t : all) t.join();
        runner.forgetThread(state);
        const cpu::Counts counts = runner.counts();
        wholes += counts.wholes;
        closed += counts.closed;
        kept += counts.kept;
    }
    const bool good = !wrong && wholes >= 20 && closed && kept;
    printf("%s: loops were translated as a whole %llu times, which was over %llu times, and code was kept %llu times, %u runs went wrong\n",
        good ? "right" : "WRONG", (unsigned long long)wholes, (unsigned long long)closed, (unsigned long long)kept, wrong.load());
    return good;
}

// What one run of the programs told of is translated ahead in the next one.
struct Remembered {
    std::vector<cpu::Ran> places;
    size_t next = 0;
    uint32_t news = 1;
    static size_t likely(void* context, cpu::Ran* to, size_t most) {
        auto& all = *static_cast<Remembered*>(context);
        size_t count = 0;
        while (count < most && all.next < all.places.size()) to[count++] = all.places[all.next++];
        return count;
    }
};
std::vector<cpu::Ran> nowTold;
bool remembers(cpu::Options options, const uint32_t* expected) {
    options.strict = true;
    options.loads = cpu::Loads::Acquire;
    options.stores = cpu::Stores::Release;
    options.room = 128 << 20;
    options.care = nullptr;
    options.often = 10;
    options.likely = Remembered::likely;
    options.countsReached = true;
    options.ran = [](void*, const cpu::Ran* places, size_t count) { nowTold.insert(nowTold.end(), places, places + count); };
    Remembered all;
    options.context = &all;
    options.news = &all.news;
    uint32_t wrong = 0;
    const auto runAll = [&](bool apart) {
        options.apart = apart;
        all.next = 0;
        nowTold.clear();
        cpu::Counts counts;
        {
            cpu::Machine runner(options);
            if (!runner.ready()) return counts;
            current = &runner;
            // Two turns, for what is made by the other thread to come into use.
            for (uint32_t turn = 0; turn < 2; turn++) {
                for (uint32_t which = 0; which < PROGRAMS; which++) {
                    cpu::State state;
                    prepare(state, which, options.wide);
                    if (runner.run(state, FINISH) != cpu::Stop::Finished || uint32_t(state.gpr[0]) != expected[which]) wrong++;
                    runner.forgetThread(state);
                }
            }
            counts = runner.counts();
        }
        return counts;
    };
    runAll(false);
    // Some were found to be of the other kind only later.
    for (const cpu::Ran& place : nowTold) {
        const bool again = std::any_of(nowTold.begin(), nowTold.end(), [&](const cpu::Ran& other) { return other.pc == place.pc && other.top == place.top && other.counted; });
        if (place.counted || !again) all.places.push_back(place);
    }
    const size_t first = all.places.size();
    const cpu::Counts known = runAll(false);
    const uint64_t ahead = known.ahead, reached = known.reached;
    const size_t second = nowTold.size();
    const uint64_t beside = runAll(true).ahead;
    // Places that are no longer right cost time and nothing else.
    for (size_t n = 0; n < first; n++) {
        cpu::Ran place = all.places[n];
        place.pc += 1 + n % 5;
        all.places.push_back(place);
        place.pc = n * 0x100001;
        all.places.push_back(place);
    }
    all.places.erase(all.places.begin(), all.places.begin() + ptrdiff_t(first));
    runAll(false);
    runAll(true);
    const bool good = !wrong && first > 50 && ahead == first && second == 0 && beside > 0 && reached > 0 && reached <= ahead;
    printf("%s: of %zu places %llu were translated ahead, %llu of them came to, and %zu were new, beside the program %llu, %u runs went wrong\n",
        good ? "right" : "WRONG", first, (unsigned long long)ahead, (unsigned long long)reached, second, (unsigned long long)beside, wrong);
    return good;
}

// Code that is written while nothing in it changes, or only a little of it.
bool looksAgain(cpu::Options options) {
    options.strict = true;
    options.loads = cpu::Loads::Acquire;
    options.stores = cpu::Stores::Release;
    options.room = 128 << 20;
    options.care = watched;
    bool good = true;
    const auto expect = [&](const char* what, bool right) {
        if (!right) printf("WRONG: %s\n", what);
        good &= right;
    };
    // mov eax, 1; jmp over; then at 32: add eax, 2; int3
    uint8_t code[64] = {0xB8, 1, 0, 0, 0, 0xEB, 32 - 7};
    const uint8_t second[] = {0x83, 0xC0, 2, 0xCC};
    memcpy(code + 32, second, sizeof(second));
    auto* const at = reinterpret_cast<uint8_t*>(CODE);
    memcpy(at, code, sizeof(code));
    {
        cpu::Machine runner(options);
        if (!runner.ready()) return false;
        current = &runner;
        cpu::State state;
        const auto gives = [&](uint32_t number) {
            state.pc = CODE;
            return runner.run(state, FINISH) == cpu::Stop::Breakpoint && uint32_t(state.gpr[0]) == number;
        };
        expect("code before any change", gives(3) && gives(3));
        const uint64_t blocks = runner.counts().blocks;
        runner.forget(CODE, 64);
        expect("code that stayed the same", gives(3) && gives(3));
        expect("nothing translated for that", runner.counts().blocks == blocks && runner.counts().kept == 2);
        at[34] = 5;
        runner.forget(CODE, 64);
        expect("code of which a part changed", gives(6) && gives(6));
        expect("only that part translated", runner.counts().blocks == blocks + 1 && runner.counts().kept == 3);
        at[34] = 7;
        runner.forget(CODE + 34, 1);
        const uint64_t entries = runner.counts().entries;
        expect("code that is jumped to straight", gives(8) && runner.counts().kept == 3);
        expect("the jump still joined", gives(8) && gives(8) && runner.counts().entries <= entries + 4);
        // A stretch that starts with a jump, and rests while the place it goes to is made anew.
        // At 64: nop; jmp to 96; at 96: mov eax, 1; int3
        const uint8_t jump[] = {0x90, 0xEB, 29}, last[] = {0xB8, 1, 0, 0, 0, 0xCC};
        memcpy(at + 64, jump, sizeof(jump));
        memcpy(at + 96, last, sizeof(last));
        const auto from = [&](uint32_t place, uint32_t number) {
            state.pc = CODE + place;
            return runner.run(state, FINISH) == cpu::Stop::Breakpoint && uint32_t(state.gpr[0]) == number;
        };
        expect("a jump alone", from(64, 1) && from(64, 1));
        for (uint8_t n = 2; n < 6; n++) {
            at[97] = n;
            runner.forget(CODE + 64, 64);
            expect("where a jump leads", from(96, n));
            at[66] = n % 2 ? 29 : 61;
            memcpy(at + 128, last, sizeof(last));
            at[129] = 77;
            expect("a jump that changed", from(64, n % 2 ? n : 77) && from(64, n % 2 ? n : 77));
        }
        runner.forgetThread(state);
    }
    options.care = loose;
    cpu::Machine runner(options);
    if (!runner.ready()) return false;
    current = &runner;
    cpu::State state;
    bool right = true;
    for (uint32_t n = 0; n < 20000; n++) {
        // Nobody says that anything changed.
        if (n % 5000 < 100) at[34] = uint8_t(n % 100);
        state.pc = CODE;
        right &= runner.run(state, FINISH) == cpu::Stop::Breakpoint && uint32_t(state.gpr[0]) == at[34] + 1u;
    }
    expect("code that looks after itself", right);
    // The first part never changes, but wants to know now and then whether it still has to look.
    expect("another look after a while", runner.counts().blocks >= 400 + 4 && runner.counts().blocks < 400 + 40);
    runner.forgetThread(state);
    printf("%s: code is looked at again\n", good ? "right" : "WRONG");
    return good;
}

// Stores through the frame register need no order where that points to the stack, however the function
// ends, and they do wherever it may be something else.
bool findsFrames(cpu::Options options) {
    options.strict = true;
    options.loads = cpu::Loads::Acquire;
    options.stores = cpu::Stores::Release;
    options.room = 128 << 20;
    options.care = nullptr;
    options.often = -1;
    auto* const base = reinterpret_cast<uint8_t*>(CODE);
    constexpr size_t LEAF = 0x1000;
    uint8_t* at = base;
    const uint8_t* stored = nullptr;
    const auto put = [&](std::initializer_list<int> bytes) { for (const int b : bytes) *at++ = uint8_t(b); };
    const auto full = [&](std::initializer_list<int> bytes) {
        if (options.wide) put({0x48});
        put(bytes);
    };
    // What comes after a call is translated by itself.
    const auto call = [&] {
        const int32_t far = int32_t(base + LEAF - at) - 5;
        put({0xE8, far & 0xFF, far >> 8 & 0xFF, far >> 16 & 0xFF, far >> 24});
    };
    const auto begin = [&] { put({0x55}), full({0x89, 0xE5}), put({0x53}), full({0x83, 0xEC, 0x20}); };  // push bp; mov bp, sp; push bx; sub sp, 32
    const auto end = [&] { full({0x83, 0xC4, 0x20}), put({0x5B, 0x5D, 0xC3}); };                         // add sp, 32; pop bx; pop bp; ret
    const auto store = [&] { stored = at, put({0x89, 0x45, 0xF0}); };                                    // mov [bp-16], eax
    const auto other = [&] { put({0x55, 0x53}), full({0x89, 0xCD}), full({0x83, 0xEC, 0x20}), call(), store(), end(); };  // mov bp, cx
    bool good = true;
    const auto expect = [&](const char* what, bool free, auto write) {
        memset(base, 0xCC, LEAF);
        base[LEAF] = 0xC3;
        at = base;
        const uint8_t* const entry = write();
        cpu::Machine runner(options);
        cpu::State state;
        prepare(state, 1, options.wide);
        state.gpr[0] = 1;
        state.gpr[1] = state.gpr[5] = DATA + 256;
        state.pc = uint64_t(entry);
        current = &runner;
        const bool finished = runner.run(state, FINISH) == cpu::Stop::Finished;
        const cpu::Counts counts = runner.counts();
        bool seen = false, ordered = false;
        for (uint64_t n = 0; n < counts.words + 1000; n++) {
            cpu::Machine::Sight sight;
            if (!runner.look(static_cast<const uint32_t*>(counts.code) + n, sight) || sight.pc != uint64_t(stored)) continue;
            seen = true;
            ordered |= sight.orders;
        }
        runner.forgetThread(state);
        if (finished && seen && ordered != free) return;
        printf("WRONG: %s: finished %d, seen %d, ordered %d\n", what, finished, seen, ordered);
        good = false;
    };
    expect("a function with a frame", true, [&] { return begin(), call(), store(), end(), base; });
    expect("one that uses the register for something else", false, [&] { return other(), base; });
    expect("one of those behind one with a frame", false, [&] {
        begin(), call(), end();
        const uint8_t* const entry = at;
        return other(), entry;
    });
    expect("a part behind the return, where a jump leads", true, [&] {
        begin(), call(), put({0x85, 0xC0, 0x75, options.wide ? 7 : 6}), end();  // test eax, eax; jnz over the end
        return call(), store(), end(), base;
    });
    expect("a part of something else behind the return", false, [&] {
        begin(), call(), end();
        const uint8_t* const entry = at;
        return call(), store(), put({0xC3}), entry;
    });
    expect("a pointer to something on the stack, which may move on", false, [&] {
        put({0x55, 0x53}), full({0x83, 0xEC, 0x20}), full({0x8D, 0x6C, 0x24, 0x10});  // lea bp, [sp+16]
        return call(), store(), end(), base;
    });
    // mov rax, rsp; push rbp; push rbx; lea rbp, [rax-32]; sub rsp, 32
    if (options.wide) expect("a frame below where the stack was", true, [&] {
        full({0x8B, 0xC4}), put({0x55, 0x53}), full({0x8D, 0x68, 0xE0}), full({0x83, 0xEC, 0x20});
        return call(), store(), end(), base;
    });
    printf("%s: frames on the stack are found\n", good ? "right" : "WRONG");
    return good;
}

// More code in one circle than a jump gets across, so some of its jumps have to go by way of another.
bool goesFar(cpu::Options options, int often) {
    options.room = 8 << 20;
    options.reach = 64 << 10;
    options.often = often;
    options.care = nullptr;
    constexpr uint32_t PIECES = 3000, STEP = 128, ADDS = 20, ROUNDS = 5;
    auto* const base = reinterpret_cast<uint8_t*>(CODE);
    memset(base, 0xCC, PIECES * STEP + 16);
    const auto put = [](uint8_t*& at, std::initializer_list<uint8_t> bytes, uint32_t number) {
        for (const uint8_t byte : bytes) *at++ = byte;
        memcpy(at, &number, 4);
        at += 4;
    };
    uint32_t sum = 0;
    for (uint32_t n = 0; n < PIECES; n++) {
        uint8_t* at = base + n * STEP;
        for (uint32_t k = 0; k < ADDS; k++) {
            put(at, {0x05}, n * k + 0x12345);  // add eax, number
            sum += n * k + 0x12345;
        }
        // jmp to the next one. After the last: sub ecx, 1; jnz to the first; int3
        if (n + 1 < PIECES) put(at, {0xE9}, uint32_t(base + (n + 1) * STEP - at - 5));
        else put(at, {0x83, 0xE9, 1, 0x0F, 0x85}, uint32_t(base - at - 9));
    }
    cpu::Machine runner(options);
    if (!runner.ready()) return false;
    current = &runner;
    cpu::State state;
    state.gpr[1] = ROUNDS;
    state.pc = CODE;
    const cpu::Stop stop = runner.run(state, FINISH);
    const uint64_t distant = runner.counts().distant;
    runner.forgetThread(state);
    const bool good = stop == cpu::Stop::Breakpoint && uint32_t(state.gpr[0]) == sum * ROUNDS && distant;
    printf("%s: %llu jumps went by way of another\n", good ? "right" : "WRONG", (unsigned long long)distant);
    return good;
}

// A room is filled further than one jump reaches only while there is memory to spare. This tells what both
// ways take, with a room of a sixteenth of the usual size.
struct Filled { uint64_t pieces, most; };
Filled fillsRooms(cpu::Options options, bool spare) {
    options.room = 24 << 20;
    options.reach = 8 << 20;
    options.care = nullptr;
    options.often = -1;
    options.spare = spare ? +[](void*, size_t) { return true; } : +[](void*, size_t) { return false; };
    const auto held = [] {
        unsigned long all = 0, now = 0;
        if (FILE* in = fopen("/proc/self/statm", "r")) {
            if (fscanf(in, "%lu %lu", &all, &now) != 2) now = 0;
            fclose(in);
        }
        return uint64_t(now) * uint64_t(sysconf(_SC_PAGESIZE));
    };
    const uint64_t before = held();
    cpu::Machine runner(options);
    if (!runner.ready()) return {};
    current = &runner;
    cpu::State state;
    Filled filled = {};
    // Until the third room begins two were full at once.
    for (uint32_t n = 0; runner.counts().rooms < 3; n++) {
        if (n) runner.forget(CODE, 6);
        uint8_t code[6] = {0xB8, 0, 0, 0, 0, 0xCC};  // mov eax, n; int3
        memcpy(code + 1, &n, 4);
        memcpy(reinterpret_cast<void*>(CODE), code, sizeof(code));
        state.pc = CODE;
        if (runner.run(state, FINISH) != cpu::Stop::Breakpoint || uint32_t(state.gpr[0]) != n) return {};
        filled.pieces++;
        if (n % 1024) continue;
        const uint64_t now = held();
        if (now > before && now - before > filled.most) filled.most = now - before;
    }
    runner.forgetThread(state);
    return filled;
}

bool sparesMemory(cpu::Options options) {
    const Filled little = fillsRooms(options, false), much = fillsRooms(options, true);
    const bool good = little.pieces && much.pieces > little.pieces * 2 && little.most < much.most;
    printf("%s: two rooms held %llu pieces in at most %.1f MB with little memory to spare, and %llu in %.1f MB with enough\n", good ? "right" : "WRONG",
        (unsigned long long)little.pieces, double(little.most) / (1 << 20), (unsigned long long)much.pieces, double(much.most) / (1 << 20));
    return good;
}

// A thread is stopped at any moment, as garbage collectors do it. Whatever it was at just then, one
// register has a certain number, the stack is one of two places, and the program is in its own code.
constexpr uint32_t HELD = 0x5EC0DE57;
constexpr uint32_t PIECE = 64, OTHER = 128;

struct {
    cpu::Machine* machine;
    cpu::State* state;
    cpu::Registers place;
    std::atomic<uint32_t> times, wrong, live, sent, changed;
    std::atomic<bool> runs;
} looked;

void look(int, siginfo_t*, void* given) {
    if (!looked.runs) return;
    auto& context = *static_cast<ucontext_t*>(given);
    auto& machine = context.uc_mcontext;
    auto* const vectors = reinterpret_cast<fpsimd_context*>(machine.__reserved);
    cpu::Registers from, seen;
    memcpy(from.x, machine.regs, sizeof(from.x));
    from.sp = machine.sp;
    from.pc = machine.pc;
    from.nzcv = uint32_t(machine.pstate) & 0xF0000000;
    memcpy(from.v, vectors->vregs, sizeof(from.v));
    looked.machine->see(*looked.state, from, seen);
    const uint32_t n = looked.times++;
    looked.live += looked.machine->holds(reinterpret_cast<void*>(from.pc));
    const bool good = uint32_t(seen.x[27]) == HELD && (seen.sp == PROGRAM_STACK || seen.sp == PROGRAM_STACK - 4 || seen.sp == PROGRAM_STACK - 8) &&
        ((seen.pc >= CODE && seen.pc < CODE + 256) || seen.pc == FINISH);
    if (!good && looked.wrong++ < 5) {
        printf("    at %llx the program has %llx, its stack at %llx, and is at %llx\n", (unsigned long long)from.pc, (unsigned long long)seen.x[27],
            (unsigned long long)seen.sp, (unsigned long long)seen.pc);
    }
    if (n % 16 || !good || seen.sp != PROGRAM_STACK || seen.pc == FINISH) return;
    // It is sent elsewhere, or gets another number in a register that nobody uses.
    cpu::Registers wanted = seen;
    const bool elsewhere = n % 32;
    if (elsewhere) wanted.pc = CODE + OTHER;
    else wanted.x[25] = n;
    switch (looked.machine->change(*looked.state, from, seen, wanted, looked.place)) {
        case cpu::Machine::Going::On: break;
        case cpu::Machine::Going::Changed:
            memcpy(machine.regs, from.x, sizeof(from.x));
            break;
        case cpu::Machine::Going::Anew: {
            // As if it had just come back from translated code, with that to do. On the last steps of the way
            // there and back this test has nothing to go back to.
            auto& state = *looked.state;
            if (from.x[28] != uint64_t(&state) || from.sp != state.frame) return;
            looked.place = wanted;
            state.wanted = &looked.place;
            looked.machine->leave(state, from);
            memcpy(machine.regs, from.x, sizeof(from.x));
            memcpy(vectors->vregs, from.v, sizeof(from.v));
            machine.sp = from.sp;
            machine.pc = from.pc;
            break;
        }
    }
    (elsewhere ? looked.sent : looked.changed)++;
}

bool isSeen(cpu::Options options) {
    options.often = 6;
    options.care = watched;
    // At 0: inc eax; call PIECE; fldpi; fsin; fstp st0; test al, 15; jnz 0; int3
    const uint8_t first[] = {0xFF, 0xC0, 0xE8, PIECE - 7, 0, 0, 0, 0xD9, 0xEB, 0xD9, 0xFE, 0xDD, 0xD8, 0xA8, 15, 0x75, uint8_t(-17), 0xCC};
    // add edx, eax; ret
    const uint8_t second[] = {0x01, 0xC2, 0xC3};
    // inc ebp; int3
    const uint8_t other[] = {0x83, 0xC5, 1, 0xCC};
    auto* const at = reinterpret_cast<uint8_t*>(CODE);
    memset(at, 0xCC, 256);
    memcpy(at, first, sizeof(first));
    memcpy(at + PIECE, second, sizeof(second));
    memcpy(at + OTHER, other, sizeof(other));
    cpu::Machine runner(options);
    if (!runner.ready()) return false;
    cpu::State state;
    state.gpr[3] = HELD;
    state.gpr[4] = PROGRAM_STACK;
    state.pc = CODE;
    current = looked.machine = &runner;
    looked.state = &state;
    struct sigaction action = {};
    action.sa_sigaction = look;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGUSR1, &action, nullptr);
    const pthread_t self = pthread_self();
    std::atomic<bool> over = false;
    // What is translated is forgotten all the time, by the other thread as well as by this one.
    std::thread asks([&] {
        for (uint32_t n = 0; !over; n++) {
            pthread_kill(self, SIGUSR1);
            if (n % 64 == 0) runner.forget(CODE, 256);
            for (uint32_t wait = 0; wait < n % 97 * 8; wait++) asm volatile("yield");
        }
    });
    uint32_t odd = 0, went = 0;
    runner.run(state, FINISH);
    looked.runs = true;
    for (const double until = now() + 3000; now() < until;) {
        const uint64_t before = state.gpr[5];
        const cpu::Stop stop = runner.run(state, FINISH);
        odd += stop != cpu::Stop::Breakpoint;
        went += uint32_t(state.gpr[5] - before);
        if (state.gpr[4] != PROGRAM_STACK || uint32_t(state.gpr[3]) != HELD) {
            odd++;
            break;
        }
        state.pc = CODE;
        state.top = 0;
    }
    looked.runs = false;
    over = true;
    asks.join();
    runner.forgetThread(state);
    current = nullptr;
    const bool good = !odd && !looked.wrong && looked.times > 1000 && looked.live && looked.live < looked.times && went;
    printf("%s: a thread was stopped %u times, %u of them in translated code, %u seen wrong; sent elsewhere %u times, was there %u, %u registers changed, %u odd ends\n",
        good ? "right" : "WRONG", looked.times.load(), looked.live.load(), looked.wrong.load(), looked.sent.load(), went, looked.changed.load(), odd);
    return good;
}

}  // namespace

int main(int count, char** arguments) {
    if (count != 5) return 2;
    setvbuf(stdout, nullptr, _IOLBF, 0);
    struct sigaction action = {};
    action.sa_sigaction = stopped;
    action.sa_flags = SA_SIGINFO;
    for (const int signal : {SIGBUS, SIGSEGV, SIGILL, SIGALRM}) sigaction(signal, &action, nullptr);
    const bool wide = atoi(arguments[1]) == 64;
    const uint32_t cases = uint32_t(atoi(arguments[2]));
    FILE* in = fopen(arguments[4], "rb");
    if (!in || !mapMemory()) return 2;

    cpu::Options options;
    options.wide = wide;
    options.read = readCode;
    std::unique_ptr<cpu::Machine> machine;
    const cpu::Extras extras = cpu::system::extras();
    const bool hasNewer = extras.newer;
    options.extras = extras;
    printf("this processor has newer loads %d, also with a distance %d, changes at once %d, check sums %d, AES %d, multiplies bits %d\n",
        extras.newer, extras.offsets, extras.atomics, extras.checkSum, extras.aes, extras.multiply);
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
            options.loads = n / 2000 % 8 == 2 ? cpu::Loads::Fenced : hasNewer && n / 2000 % 4 == 0 ? cpu::Loads::Newer : cpu::Loads::Acquire;
            options.stores = n / 2000 % 16 == 2 ? cpu::Stores::Fenced : n / 2000 % 16 == 4 ? cpu::Stores::Barred : cpu::Stores::Release;
            // The older instructions have to do as well.
            const bool all = n / 4000 % 2 == 0;
            options.extras.offsets = extras.offsets && all;
            options.extras.atomics = extras.atomics && all;
            options.extras.checkSum = extras.checkSum && all;
            // Here code changes with every case, which may be told in different ways.
            options.care = n / 2000 % 3 == 1 ? watched : n / 2000 % 3 == 2 ? loose : nullptr;
            // Mostly each piece is translated as a whole as soon as it comes.
            options.often = n / 2000 % 5 < 3 ? 0 : -1;
            options.apart = false;
            alarm(60);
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
        running = &state;
        caseNumber = n;
        const cpu::Stop stop = machine->run(state, 0);
        running = nullptr;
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

    alarm(120);
    options.extras = extras;
    if (!loadProgram(arguments[3])) return 2;
    uint32_t expected[PROGRAMS];
    if (fread(expected, sizeof(expected), 1, in) != 1) return 2;
    // What it takes for the best there is, and without the newer loads.
    cpu::Options chosen[2];
    for (const bool newer : {true, false}) {
        cpu::Options& best = chosen[!newer];
        best.extras = newer ? extras : cpu::Extras{};
        const cpu::OrderCosts costs = cpu::system::fastestOrder(best, newer && hasNewer);
        if (newer && !hasNewer) continue;
        for (int way = 0; way < cpu::OrderCosts::WAYS; way++) {
            const uint16_t* const of = costs.of[way];
            printf("%s: %u %u %u %u %% of the usual way for reading, both, writing, far away\n", cpu::OrderCosts::NAMES[way], of[0], of[1], of[2], of[3]);
        }
        printf("the fastest order %s: %s loads%s, %s stores\n", newer ? "with all there is" : "of old processors",
            best.loads == cpu::Loads::Fenced ? "fenced" : best.loads == cpu::Loads::Newer ? "newer" : "acquiring",
            newer && best.extras.offsets ? " also with a distance" : "", best.stores == cpu::Stores::Fenced ? "fenced" : best.stores == cpu::Stores::Barred ? "barred" : "releasing");
    }
    // What became of one program, to be read.
    for (uint32_t which = 0; which < PROGRAMS; which++) {
        options.strict = true;
        options.loads = cpu::Loads::Acquire;
        options.stores = cpu::Stores::Release;
        options.care = nullptr;
        options.often = 0;
        options.apart = false;
        cpu::Machine runner(options);
        cpu::State state;
        prepare(state, which, wide);
        current = &runner;
        runner.run(state, FINISH);
        // Where the time goes, for those with fractions.
        if (which >= WHOLE_PROGRAMS) {
            for (uint32_t& n : samples) n = 0;
            samplesElsewhere = 0;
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
            // Each place with how often it was there and with the instruction of the program.
            const std::string times = "times" + std::to_string(which) + ".txt";
            FILE* const out = fopen(times.c_str(), "w");
            uint32_t all = samplesElsewhere, orders = 0;
            for (uint32_t n = 0; n < std::size(samples); n++) {
                if (!samples[n]) continue;
                cpu::Machine::Sight sight = {};
                runner.look(static_cast<const uint32_t*>(runner.counts().code) + n, sight);
                all += samples[n];
                if (sight.orders) orders += samples[n];
                if (out) fprintf(out, "%x %u %llx\n", n * 4, samples[n], (unsigned long long)sight.pc);
            }
            if (out) fclose(out);
            printf("program %u was looked at %u times: %u outside of its code, %u at what keeps the order of memory\n", which, all, samplesElsewhere, orders);
        }
        const std::string name = "written" + std::to_string(which) + ".bin";
        if (FILE* out = fopen(name.c_str(), "wb")) {
            fwrite(runner.counts().code, 4, runner.counts().words + 400, out);
            fclose(out);
        }
        // What was translated as a whole lies in the second part of the room.
        const std::string whole = "whole" + std::to_string(which) + ".bin";
        if (FILE* out = fopen(whole.c_str(), "wb")) {
            fwrite(static_cast<const uint8_t*>(runner.counts().code) + (1 << 20), 4, runner.counts().words, out);
            fclose(out);
        }
    }
    // How fast the smallest programs are depends on where their code happens to lie: the very same code
    // differs by a quarter. So another program comes first in each turn of a comparison.
    const char* const turnText = getenv("GAMEDECK_TEST_TURN");
    const uint32_t before = turnText ? uint32_t(atoi(turnText)) : 0;
    for (const std::string way : {"ordered", "newer", "distant", "fenced", "barred", "chosen", "older", "told", "loose", "first", "whole", "crowded", "far", "suspicious"}) {
        if (way == "newer" && !hasNewer) continue;
        if (way == "distant" && !extras.offsets) continue;
        options.strict = way != "loose";
        options.extras = extras;
        options.extras.offsets = way == "distant";
        options.loads = way == "newer" || way == "distant" ? cpu::Loads::Newer : way == "fenced" || way == "barred" ? cpu::Loads::Fenced : cpu::Loads::Acquire;
        options.stores = way == "fenced" ? cpu::Stores::Fenced : way == "barred" ? cpu::Stores::Barred : cpu::Stores::Release;
        // What was found to be the fastest, to see whether that is true.
        if (way == "chosen" || way == "older") {
            const cpu::Options& best = chosen[way == "older"];
            options.extras = best.extras;
            options.loads = best.loads;
            options.stores = best.stores;
        }
        // The program says that order matters for one in eight of its instructions.
        options.free = way != "told" ? nullptr : +[](void*, uint64_t from, uint64_t to, uint64_t* bits) {
            for (uint64_t at = from; at < to; at++) if (at * 2654435761u >> 29 & 7) bits[(at - from) / 64] |= 1ull << (at - from) % 64;
        };
        options.care = way == "suspicious" ? loose : nullptr;
        // Only stretches, or all that belongs together at once, or as it is for programs.
        options.often = way == "first" ? -1 : way == "whole" ? 0 : 10;
        options.apart = way != "whole";
        // Here the room for code is too small for even one program at once.
        options.room = way == "crowded" ? 8 << 10 : way == "far" ? 8 << 20 : 128 << 20;
        // And here a direct jump gets no further than to a small part of it.
        options.reach = way == "far" ? (wide ? 64 : 128) << 10 : 128 << 20;
        cpu::Machine runner(options);
        if (!runner.ready()) return 2;
        current = &runner;
        double learning = 0;
        for (uint32_t n = 0; n < PROGRAMS; n++) {
            const uint32_t which = (n + before) % PROGRAMS;
            cpu::State state;
            prepare(state, which, wide);
            alarm(60);
            const double start = now();
            const cpu::Stop stop = runner.run(state, FINISH);
            const double first = now() - start;
            // Some take less than a tenth of a millisecond, so one run would say little. What runs often is
            // translated once more meanwhile, and the best run is one that has nothing left to do with that.
            constexpr int AGAIN = 12;
            double translated = first, native = 0;
            uint64_t left = 0;
            bool good = stop == cpu::Stop::Finished && uint32_t(state.gpr[0]) == expected[which];
            for (int turn = 0; turn < AGAIN; turn++) {
                cpu::State next;
                prepare(next, which, wide);
                next.table = state.table;
                // What is translated anew comes to lie further and further from the rest.
                if (way == "far") runner.forget(CODE + 4096 * uint64_t(turn % 4), 4096);
                const uint64_t entries = runner.counts().entries;
                const double startAgain = now();
                runner.run(next, FINISH);
                const double took = now() - startAgain;
                left = runner.counts().entries - entries;
                if (took < translated) translated = took;
                good &= uint32_t(next.gpr[0]) == expected[which];
            }
            learning += first - translated;
            for (int turn = 0; turn < AGAIN; turn++) {
                const double startNative = now();
                const uint32_t own = run(which);
                const double took = now() - startNative;
                if (!turn || took < native) native = took;
                good &= which >= WHOLE_PROGRAMS || own == expected[which];
            }
            printf("%s program %u, %s memory: %.4f ms, compiled for this processor %.4f ms, started %llu times\n", good ? "right" : "WRONG",
                which, way.c_str(), translated, native, (unsigned long long)left);
            if (good) continue;
            wrong++;
            printf("    stopped with %u at %llx, gave %08x, should be %08x\n", uint32_t(stop), (unsigned long long)state.pc,
                uint32_t(state.gpr[0]), expected[which]);
        }
        const cpu::Counts counts = runner.counts();
        printf("%llu stretches, %llu instructions became %llu and %llu that are seldom needed, %llu times whole parts, which took %.2f ms\n",
            (unsigned long long)counts.blocks, (unsigned long long)counts.instructions, (unsigned long long)counts.words,
            (unsigned long long)counts.coldWords, (unsigned long long)counts.wholes, learning);
    }
    alarm(120);
    options.care = nullptr;
    if (!changesRooms(options)) wrong++;
    options.care = watched;
    if (!changesRooms(options)) wrong++;
    if (!looksAgain(options)) wrong++;
    if (!findsFrames(options)) wrong++;
    for (const int often : {-1, 2}) if (!goesFar(options, often)) wrong++;
    if (!changesLoops(options)) wrong++;
    if (!sparesMemory(options)) wrong++;
    if (!isSeen(options)) wrong++;
    // Those before wrote their own code there.
    if (!loadProgram(arguments[3]) || !remembers(options, expected)) wrong++;
    return wrong ? 1 : 0;
}
