// A program for Windows that does what programs do and translators stumble over.
#include <windows.h>
#include <immintrin.h>
#include <intrin.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

static int failures = 0;
static void check(const char* name, bool good) {
    printf("%s %s\n", good ? "ok    " : "FAILED", name);
    fflush(stdout);
    failures += !good;
}

static DWORD caughtCode;
static ULONG_PTR caughtAddress;
static void* resume;

static LONG WINAPI skip(EXCEPTION_POINTERS* p) {
    if (!resume) return EXCEPTION_CONTINUE_SEARCH;
    caughtCode = p->ExceptionRecord->ExceptionCode;
    caughtAddress = p->ExceptionRecord->NumberParameters > 1 ? p->ExceptionRecord->ExceptionInformation[1] : 0;
#ifdef _WIN64
    p->ContextRecord->Rip = DWORD64(resume);
#else
    p->ContextRecord->Eip = DWORD(resume);
#endif
    resume = nullptr;
    return EXCEPTION_CONTINUE_EXECUTION;
}

using Function = int (*)();

static void faults() {
    void* const handler = AddVectoredExceptionHandler(1, skip);
    int before = 41;
    volatile uintptr_t nowhere = 0x1234;
#ifdef _WIN64
#define AT_END "leaq 1f(%%rip), %%rax\n\tmovq %%rax, %0\n\t"
#else
#define AT_END "movl $1f, %0\n\t"
#endif
    __asm__ volatile(AT_END "movl (%1), %%eax\n1:" : "=m"(resume) : "r"(nowhere) : "eax", "memory");
    check("a read from nowhere", caughtCode == EXCEPTION_ACCESS_VIOLATION && caughtAddress == 0x1234 && ++before == 42);
    __asm__ volatile(AT_END "xorl %%edx, %%edx\n\tmovl $5, %%eax\n\txorl %%ecx, %%ecx\n\tdivl %%ecx\n1:" : "=m"(resume) : : "eax", "ecx", "edx", "memory");
    check("a division by zero", caughtCode == EXCEPTION_INT_DIVIDE_BY_ZERO);
    __asm__ volatile(AT_END "ud2\n1:" : "=m"(resume) : : "eax", "memory");
    check("an instruction that is none", caughtCode == EXCEPTION_ILLEGAL_INSTRUCTION);
    __asm__ volatile(AT_END "int3\n1:" : "=m"(resume) : : "eax", "memory");
    check("a breakpoint", caughtCode == EXCEPTION_BREAKPOINT);
    RemoveVectoredExceptionHandler(handler);
}

static void changingCode() {
    auto* const code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    const uint8_t start[] = {0xB8, 1, 0, 0, 0, 0xC3};
    memcpy(code, start, sizeof(start));
    bool good = true;
    for (int n = 0; n < 200; n++) {
        code[1] = uint8_t(n);
        good &= Function(code)() == n;
    }
    check("code that changes", good);
    // Writes over the instruction that comes right after.
    const uint8_t itself[] = {0xC6, 0x05, 0, 0, 0, 0, 7, 0xB8, 1, 0, 0, 0, 0xC3};
    memcpy(code + 64, itself, sizeof(itself));
    // The place is told from the end of the instruction in 64-bit code.
    const uint32_t place = sizeof(void*) == 8 ? 1 : uint32_t(uintptr_t(code + 64 + 8));
    memcpy(code + 66, &place, 4);
    check("code that changes itself", Function(code + 64)() == 7);
    auto* const other = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    memcpy(other, start, sizeof(start));
    DWORD old = 0;
    VirtualProtect(other, 4096, PAGE_EXECUTE_READ, &old);
    good = Function(other)() == 1 && old == PAGE_READWRITE;
    VirtualProtect(other, 4096, PAGE_READWRITE, &old);
    other[1] = 9;
    VirtualProtect(other, 4096, PAGE_EXECUTE_READ, &old);
    check("code whose protection changes", good && Function(other)() == 9);
    VirtualFree(other, 0, MEM_RELEASE);
    VirtualFree(code, 0, MEM_RELEASE);
}

// Runtimes such as Mono write code for several threads side by side, while others run what is there.
static void codeForThreads() {
    constexpr int THREADS = 6, PAGES = 60, TURNS = 40;
    auto* const code = static_cast<uint8_t*>(VirtualAlloc(nullptr, PAGES * 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    std::atomic<int> wrong = 0, arrived = 0, going = THREADS;
    std::vector<std::thread> all;
    for (int t = 0; t < THREADS; t++) all.emplace_back([&, t] {
        for (int page = 0; page < PAGES; page++) {
            // All of them at the same page.
            for (arrived++; arrived < (page + 1) * THREADS;) SwitchToThread();
            uint8_t* const own = code + page * 4096 + t * 64;
            const uint8_t start[] = {0xB8, 1, 0, 0, 0, 0xC3};
            memcpy(own, start, sizeof(start));
            for (int n = 0; n < TURNS; n++) {
                const int number = page << 16 | t << 8 | n;
                memcpy(own + 1, &number, 4);
                // An x86 processor notices by itself, so not every program says it.
                if (n % 2) FlushInstructionCache(GetCurrentProcess(), own, sizeof(start));
                wrong += Function(own)() != number;
            }
        }
        going--;
    });
    // And one that says again what holds already.
    all.emplace_back([&] {
        while (going) {
            DWORD old;
            const int page = arrived / THREADS;
            VirtualProtect(code + (page < PAGES ? page : PAGES - 1) * 4096, 4096, PAGE_EXECUTE_READWRITE, &old);
            Sleep(0);
        }
    });
    for (auto& t : all) t.join();
    if (wrong) printf("       %d of %d were what had been there before\n", int(wrong), THREADS * PAGES * TURNS);
    check("code written for several threads", !wrong);
    VirtualFree(code, 0, MEM_RELEASE);
}

// A function that runs a lot, in a page where others are still being written. Once that is over it has
// to be as fast as before.
static void codeBesideWrites() {
    auto* const code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    // mov ecx, 100000; xor eax, eax; again: add eax, ecx; dec ecx; jnz again; ret
    const uint8_t adds[] = {0xB9, 0xA0, 0x86, 1, 0, 0x31, 0xC0, 0x01, 0xC8, 0xFF, 0xC9, 0x75, 0xFA, 0xC3};
    memcpy(code, adds, sizeof(adds));
    LARGE_INTEGER rate;
    QueryPerformanceFrequency(&rate);
    bool good = true;
    const auto time = [&](int times) {
        LARGE_INTEGER from, to;
        QueryPerformanceCounter(&from);
        for (int n = 0; n < times; n++) good &= Function(code)() == 705082704;
        QueryPerformanceCounter(&to);
        return double(to.QuadPart - from.QuadPart) * 1e6 / double(rate.QuadPart) / times;
    };
    const double alone = time(100);
    double beside = 0;
    for (int n = 0; n < 1000; n++) {
        uint8_t* const at = code + 1024 + n % 64 * 16;
        const uint8_t gives[] = {0xB8, uint8_t(n), uint8_t(n >> 8), 0, 0, 0xC3};
        memcpy(at, gives, sizeof(gives));
        good &= Function(at)() == n;
        if (n % 100 == 99) beside += time(1) / 10;
    }
    Sleep(400);
    time(10);
    const double after = time(100);
    printf("       a function took %.0f us alone, %.0f beside others being written, %.0f after that\n", alone, beside, after);
    check("code beside code that is written", good);
    VirtualFree(code, 0, MEM_RELEASE);
}

// Methods that a program writes while it runs lie in small pieces between numbers that change all the
// time, on pages where all of that is allowed. Some threads run what counts beside itself, and one
// writes a method there that it runs at once.
static void codeBesideNumbers() {
    constexpr int TURNS = 20000;
    const DWORD start = GetTickCount();
    for (int count = 1; count <= 2; count++) {
        auto* const page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        std::atomic<int> wrong = 0;
        std::vector<std::thread> all;
        for (int t = 0; t < count; t++) all.emplace_back([&, t] {
            // The last of them reaches into the next page, and so does its number.
            uint8_t* const own = page + (t ? 4096 - 16 : 256);
            // lock inc dword ptr [own + 32]; mov eax, [own + 32]; ret
            uint8_t counts[] = {0xF0, 0xFF, 0x05, 0, 0, 0, 0, 0x8B, 0x05, 0, 0, 0, 0, 0xC3};
            const auto place = [&](int end) { return sizeof(void*) == 8 ? uint32_t(32 - end) : uint32_t(uintptr_t(own + 32)); };
            const uint32_t first = place(7), second = place(13);
            memcpy(counts + 3, &first, 4);
            memcpy(counts + 9, &second, 4);
            memcpy(own, counts, sizeof(counts));
            for (int n = 1; n <= TURNS; n++) wrong += Function(own)() != n;
        });
        all.emplace_back([&] {
            for (int n = 0; n < TURNS; n++) {
                uint8_t* const own = page + 1024 + n % 32 * 32;
                const uint8_t gives[] = {0xB8, uint8_t(n), uint8_t(n >> 8), 0, 0, 0xC3};
                memcpy(own, gives, sizeof(gives));
                wrong += Function(own)() != n;
            }
        });
        for (auto& t : all) t.join();
        if (wrong) printf("       %d calls gave something else with %d threads\n", int(wrong), count);
        check(count == 1 ? "code between numbers" : "code between numbers of two threads", !wrong);
        VirtualFree(page, 0, MEM_RELEASE);
    }
    printf("       that took %lu ms\n", GetTickCount() - start);
}

static void threads() {
    std::atomic<int> sum = 0;
    long plain = 0;
    CRITICAL_SECTION section;
    InitializeCriticalSection(&section);
    std::vector<std::thread> all;
    for (int t = 0; t < 6; t++) all.emplace_back([&] {
        for (int n = 0; n < 20000; n++) {
            sum++;
            EnterCriticalSection(&section);
            plain++;
            LeaveCriticalSection(&section);
        }
    });
    for (auto& t : all) t.join();
    check("threads", sum == 120000 && plain == 120000);

    // One thread hands numbers to another without any lock, as x86 allows.
    static volatile int data, ready;
    bool good = true;
    std::thread giver([&] {
        for (int n = 1; n < 200000; n++) {
            data = n;
            __asm__ volatile("" : : : "memory");
            ready = n;
        }
    });
    for (int seen = 0; seen < 199999;) {
        seen = ready;
        __asm__ volatile("" : : : "memory");
        good &= data >= seen;
    }
    giver.join();
    check("memory seen in order", good);
}

// Compilers may list the places where order matters. This program has such a list for the two functions
// here: only what is done with the flag is on it.
#ifdef _WIN64
#define NAME(name) #name
#define LIST ".long 320\n .zero 252\n .quad told_list\n .zero 56\n"
__asm__(R"(
    .text
told_start:
    .globl toldGive, toldTake
toldGive:
    movl %r8d, (%rcx)
    movl %r8d, 128(%rcx)
told_give:
    movl %r8d, (%rdx)
    ret
toldTake:
told_take:
    movl (%rdx), %eax
    movl (%rcx), %r8d
    movl 128(%rcx), %r9d
    subl %eax, %r8d
    subl %eax, %r9d
    orl %r9d, %r8d
    movl %r8d, 256(%rcx)
    ret
told_end:
)");
#else
#define NAME(name) "_" #name
#define LIST ".long 192\n .zero 156\n .long told_list\n .zero 28\n"
__asm__(R"(
    .text
told_start:
    .globl _toldGive, _toldTake
_toldGive:
    movl 4(%esp), %ecx
    movl 8(%esp), %edx
    movl 12(%esp), %eax
    movl %eax, (%ecx)
    movl %eax, 128(%ecx)
told_give:
    movl %eax, (%edx)
    ret
_toldTake:
    movl 4(%esp), %ecx
    movl 8(%esp), %edx
    pushl %esi
told_take:
    movl (%edx), %eax
    movl (%ecx), %edx
    movl 128(%ecx), %esi
    subl %eax, %edx
    subl %eax, %esi
    orl %esi, %edx
    movl %edx, 256(%ecx)
    popl %esi
    ret
told_end:
)");
#endif
__asm__(".section .rdata,\"dr\"\n .p2align 4\n .globl " NAME(_load_config_used) "\n" NAME(_load_config_used) ":\n" LIST R"(
    .p2align 2
told_list:
    .long 24, 0x10000
    .rva told_places
    .long 8
    .rva told_range
    .long 8
told_places:
    .rva told_give, told_take
told_range:
    .rva told_start
    .long told_end - told_start
    .text
)");
extern "C" void toldGive(uint32_t* data, uint32_t* flag, uint32_t number);
extern "C" uint32_t toldTake(uint32_t* data, uint32_t* flag);  // the flag; data[64] is below zero if the data is older

static void told() {
    constexpr uint32_t COUNT = 2000000;
    alignas(64) static uint32_t data[96];
    alignas(64) static uint32_t flag;
    std::thread giver([] { for (uint32_t n = 1; n <= COUNT; n++) toldGive(data, &flag, n); });
    uint32_t stale = 0;
    for (uint32_t seen = 0; seen < COUNT;) {
        seen = toldTake(data, &flag);
        stale += data[64] >> 31;
    }
    giver.join();
    if (stale) printf("       %u times the data was older than the flag\n", stale);
    check("order where the program asks for it", !stale);
    int about[4];
    __cpuid(about, 0x40000000);
    if (about[1] != 0x69766544) return;
    __cpuid(about, 0x40000001);
    printf("       order of memory: way %x, %d modules tell where it matters\n", about[0], about[1]);
    check("a program that tells where order matters", about[1] >= 1);
    printf("       %d parts ran often and were translated as a whole\n", about[2]);
    check("code that runs often", about[2] >= 1);
}

// A jump that is never taken may lead anywhere, for example into numbers. Whoever reads ahead there
// must leave them as they are.
static void jumpNowhere() {
    constexpr size_t PAGE = 0x1000;
    auto* const memory = static_cast<uint8_t*>(VirtualAlloc(nullptr, 2 * PAGE, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    DWORD before;
    VirtualProtect(memory + PAGE, PAGE, PAGE_READWRITE, &before);
    static const uint8_t code[] = {
        0x55,                           // push rbp
#ifdef _WIN64
        0x48,
#endif
        0x89, 0xE5,                     // mov rbp, rsp
        0xEB, 0x00,                     // jmp to the next instruction, where new code starts
        0x8B, 0x45, sizeof(void*),      // mov eax, [rbp + ...]: the return address, which is not zero
        0x85, 0xC0,                     // test eax, eax
        0x75, 0x05,                     // jnz over the next jump
        0xE9, 0, 0, 0, 0,               // jmp into the numbers
        0x5D, 0xC3};                    // pop rbp; ret
    memcpy(memory, code, sizeof(code));
    const int32_t distance = int32_t(PAGE + 64 - (sizeof(code) - 2));
    memcpy(memory + sizeof(code) - 6, &distance, 4);
    FlushInstructionCache(GetCurrentProcess(), memory, sizeof(code));
    const uint32_t got = reinterpret_cast<uint32_t (*)()>(memory)();
    MEMORY_BASIC_INFORMATION info = {};
    VirtualQuery(memory + PAGE, &info, sizeof(info));
    if (info.Protect != PAGE_READWRITE) printf("       the numbers were left with protection %lx\n", info.Protect);
    check("a jump into numbers that is never taken", got && info.Protect == PAGE_READWRITE);
    VirtualFree(memory, 0, MEM_RELEASE);
}

// The last function of a page, with numbers behind it, as runtimes have it: their methods fill whole
// blocks, and whose memory comes next is anybody's guess. The translator's own may.
static void codeBeforeNumbers() {
    constexpr size_t PAGE = 0x1000;
    auto* const memory = static_cast<uint8_t*>(VirtualAlloc(nullptr, 2 * PAGE, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    DWORD before;
    VirtualProtect(memory + PAGE, PAGE, PAGE_READWRITE, &before);
    const auto gives = [](uint8_t* at, int number) {
        const uint8_t code[] = {0xB8, uint8_t(number), uint8_t(number >> 8), 0, 0, 0xC3};
        memcpy(at, code, sizeof(code));
        return reinterpret_cast<int (*)()>(at)() == number;
    };
    bool good = true;
    for (int n = 0; n < 8; n++) good &= gives(memory + PAGE - 6 - n * 6, n + 1);
    MEMORY_BASIC_INFORMATION info = {};
    VirtualQuery(memory + PAGE, &info, sizeof(info));
    if (info.Protect != PAGE_READWRITE) printf("       the numbers were left with protection %lx\n", info.Protect);
    check("code right before numbers", good && info.Protect == PAGE_READWRITE);

    // One that lies in both pages, of which only the part in the second one changes.
    VirtualProtect(memory + PAGE, PAGE, PAGE_EXECUTE_READWRITE, &before);
    good = gives(memory + PAGE - 2, 1);
    for (int n = 0; n < 200; n++) {
        memory[PAGE] = uint8_t(n);
        good &= reinterpret_cast<int (*)()>(memory + PAGE - 2)() == (n << 8 | 1);
    }
    check("code in two pages", good);
    VirtualFree(memory, 0, MEM_RELEASE);
}

#ifndef _WIN64
// Below a 32-bit program there is a 64-bit Windows, which keeps places in each thread for libraries that
// ask for one. Whoever uses one without that shares it with the next library that does.
static void places() {
    // This thread as that Windows sees it. All of this lies where a 32-bit program can read it too.
    const auto* const thread = reinterpret_cast<const uint8_t*>(__readfsdword(0xF70));
    const auto* const process = *reinterpret_cast<const uint8_t* const*>(thread + 0x60);
    const auto* const given = reinterpret_cast<const uint32_t*>(process + 0x80);
    const auto* const what = reinterpret_cast<const uint64_t*>(thread + 0x1480);
    int wrong = 0;
    for (int n = 0; n < 64; n++) {
        if (!what[n] || given[n / 32] >> n % 32 & 1) continue;
        printf("       place %d of the thread is in use, but was given to nobody\n", n);
        wrong++;
    }
    check("places of the thread", !wrong);
}
#endif

// The translator's rooms for code are its own. A page of one that is kept from being written would
// stop everybody as soon as the room is filled up to there.
static void rooms() {
    constexpr size_t ROOM = 128 << 20;
    int broken = 0, parts = 0;
    size_t size = 0;
    void* whole = nullptr;
    MEMORY_BASIC_INFORMATION info;
    for (uint8_t *at = nullptr, *next; VirtualQuery(at, &info, sizeof(info)); at = next) {
        next = static_cast<uint8_t*>(info.BaseAddress) + info.RegionSize;
        if (next <= at) break;
        if (info.State == MEM_FREE || info.AllocationProtect != PAGE_EXECUTE_READWRITE) continue;
        if (info.AllocationBase != whole) size = 0, parts = 0;
        whole = info.AllocationBase;
        size += info.RegionSize;
        parts++;
        if (size >= ROOM && parts > 1) broken++;
    }
    if (broken) printf("       %d rooms are in parts\n", broken);
    check("rooms for code are whole", !broken);
}

// How engines such as Unity hand their drawing over to a thread of its own: commands go into a ring,
// and only how far it is filled tells the other thread that they are there. Without the order that
// x86 promises, the end of a command is still what was there a round before.
static void ring() {
    struct Command {
        uint64_t number;
        float setup[24];
        uint64_t last[2];
    };
    constexpr uint32_t SIZE = 16384, ROOM = SIZE / sizeof(Command), COUNT = 3000000;
    static uint8_t memory[SIZE];
    static struct {
        alignas(64) volatile uint32_t filled;
        alignas(64) volatile uint32_t emptied;
    } count;
    count.filled = count.emptied = 0;
    const DWORD start = GetTickCount();
    std::thread drawing([] {
        for (uint32_t n = 0; n < COUNT; n++) {
            Command command;
            command.number = n;
            for (int k = 0; k < 24; k++) command.setup[k] = float(n + uint32_t(k));
            while (n - count.emptied >= ROOM) _mm_pause();
            auto* const to = reinterpret_cast<Command*>(memory) + n % ROOM;
            memcpy(to, &command, offsetof(Command, last));
            __asm__ volatile("" : : : "memory");
            const_cast<volatile uint64_t&>(to->last[0]) = n * 3ull;
            const_cast<volatile uint64_t&>(to->last[1]) = n * 5ull;
            __asm__ volatile("" : : : "memory");
            count.filled = n + 1;
        }
    });
    uint32_t stale = 0, ends = 0;
    for (uint32_t n = 0; n < COUNT; n++) {
        while (count.filled == n) _mm_pause();
        __asm__ volatile("" : : : "memory");
        Command command;
        memcpy(&command, reinterpret_cast<Command*>(memory) + n % ROOM, sizeof(command));
        __asm__ volatile("" : : : "memory");
        count.emptied = n + 1;
        const bool head = command.number == n && command.setup[0] == float(n) && command.setup[23] == float(n + 23);
        const bool end = command.last[0] == n * 3ull && command.last[1] == n * 5ull;
        stale += !head || !end;
        ends += head && !end;
    }
    drawing.join();
    printf("       %u stale commands of %u, %u of them only at the end, %lu ms\n", stale, COUNT, ends, GetTickCount() - start);
    check("commands for another thread", !stale);
}

// Locks and counters at addresses that are no multiple of their size, some of them across two
// parts of 16 bytes, which no processor for ARM changes at once.
static void unevenLocks() {
    alignas(64) static char room[1024];
    bool good = true;
    for (const int offset : {2, 5, 7}) {
        auto* const section = reinterpret_cast<CRITICAL_SECTION*>(room + offset);
        InitializeCriticalSection(section);
        char* const counters = room + 512 + 128 * (offset == 5) + 256 * (offset == 7);
        long plain = 0;
        std::vector<std::thread> all;
        for (int t = 0; t < 4; t++) all.emplace_back([&] {
            for (int n = 0; n < 3000; n++) {
                __asm__ volatile("lock incl %0" : "+m"(*reinterpret_cast<int*>(counters + 14)) : : "cc");
                __asm__ volatile("lock incl %0" : "+m"(*reinterpret_cast<int*>(counters + 35)) : : "cc");
                __asm__ volatile("lock incw %0" : "+m"(*reinterpret_cast<short*>(counters + 63)) : : "cc");
                int one = 1;
                __asm__ volatile("lock xaddl %1, %0" : "+m"(*reinterpret_cast<int*>(counters + 73)), "+r"(one) : : "cc");
                EnterCriticalSection(section);
                plain++;
                LeaveCriticalSection(section);
            }
        });
        for (auto& t : all) t.join();
        int a, b, d;
        short c;
        memcpy(&a, counters + 14, 4);
        memcpy(&b, counters + 35, 4);
        memcpy(&c, counters + 63, 2);
        memcpy(&d, counters + 73, 4);
        if (a != 12000 || b != 12000 || c != 12000 || d != 12000 || plain != 12000) {
            good = false;
            printf("       at %d: %d %d %d %d %ld\n", offset, a, b, c, d, plain);
        }
        DeleteCriticalSection(section);
    }
    check("locks at odd addresses", good);
}

// What programs do that clean up memory by themselves.
static volatile bool finish;
static volatile uintptr_t low, high;
static volatile int started;

static DWORD WINAPI busy(void*) {
    char room[4096];
    low = uintptr_t(room);
    high = uintptr_t(room) + 65536;
    std::vector<int> some;
    started = started + 1;
    while (!finish) {
        for (int n = 0; n < 100; n++) some.push_back(n);
        some.clear();
    }
    return 0;
}

static void stopping() {
    std::vector<HANDLE> all;
    for (int n = 0; n < 3; n++) {
        all.push_back(CreateThread(nullptr, 0, busy, nullptr, 0, nullptr));
        // Its own stack is the one that is remembered only once it says so itself.
        while (started <= n) Sleep(1);
    }
    Sleep(5);
    bool good = true;
    [[maybe_unused]] int close = 0;
    for (int n = 0; n < 200; n++) {
        for (HANDLE t : all) {
            const DWORD before = SuspendThread(t);
            if (before) printf("round %d: stopped %lu times already, error %lu\n", n, before, GetLastError());
            good &= before == 0;
        }
        CONTEXT context = {};
        context.ContextFlags = CONTEXT_FULL;
        good &= GetThreadContext(all[2], &context) != 0;
#ifndef _WIN64
        close += context.Esp > low - 65536 && context.Esp < high && context.Eip > 0x10000;
#endif
        // Something that was never run before, while everybody else stands still.
        auto* const code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        const uint8_t bytes[] = {0xB8, uint8_t(n), 0, 0, 0, 0xC3};
        memcpy(code, bytes, sizeof(bytes));
        const int answer = Function(code)();
        if (answer != n) printf("round %d: %d at %p\n", n, answer, static_cast<void*>(code));
        good &= answer == n;
        VirtualFree(code, 0, MEM_RELEASE);
        for (HANDLE t : all) ResumeThread(t);
    }
    finish = true;
    WaitForMultipleObjects(DWORD(all.size()), all.data(), TRUE, INFINITE);
    for (HANDLE t : all) CloseHandle(t);
    check("stopping threads", good);
#ifndef _WIN64
    check("registers of a stopped thread", close == 200);
#endif
}

// Writes new code again and again and runs it, so that there is always something to translate.
static DWORD WINAPI writer(void* count) {
    auto* const code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1 << 16, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    for (uint32_t n = 0; !finish; n++) {
        uint8_t* const at = code + n % 1024 * 64;
        const uint8_t bytes[] = {0xB8, uint8_t(n), uint8_t(n >> 8), uint8_t(n >> 16), 0, 0xC3};
        memcpy(at, bytes, sizeof(bytes));
        FlushInstructionCache(GetCurrentProcess(), at, sizeof(bytes));
        const uint32_t got = reinterpret_cast<uint32_t (*)()>(at)();
        if (got != (n & 0xFFFFFF)) {
            printf("       code number %u gave %u\n", n, got);
            return 1;
        }
        InterlockedIncrement(static_cast<volatile LONG*>(count));
    }
    return 0;
}

// Browsers look at their own threads all the time: stop one, see where it is, let it go on.
static void looking() {
    finish = false;
    HANDLE all[4];
    static volatile LONG counts[4];
    for (int n = 0; n < 4; n++) all[n] = CreateThread(nullptr, 0, writer, const_cast<LONG*>(&counts[n]), 0, nullptr);
    // At first nobody stops them.
    Sleep(1000);
    printf("       alone: %ld %ld %ld %ld\n", counts[0], counts[1], counts[2], counts[3]);
    int lost = 0, gone = 0;
    for (int n = 0; n < 4000; n++) {
        const HANDLE one = all[n % 4];
        CONTEXT context;
        context.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread(one) == DWORD(-1)) {
            gone++;
            continue;
        }
        GetThreadContext(one, &context);
        // Nobody else may have let it go on in the meantime.
        lost += ResumeThread(one) == 0;
    }
    bool going = true;
    for (int n = 0; n < 4; n++) {
        const LONG before = counts[n];
        for (int wait = 0; wait < 200 && counts[n] == before; wait++) Sleep(10);
        going &= counts[n] != before;
    }
    finish = true;
    going &= WaitForMultipleObjects(4, all, TRUE, 10000) == WAIT_OBJECT_0;
    for (const HANDLE one : all) {
        DWORD result = 1;
        GetExitCodeThread(one, &result);
        if (result) printf("       a thread ended with %lx\n", result);
        going &= result == 0;
        CloseHandle(one);
    }
    if (lost) printf("       %d of 4000 went on although they were stopped\n", lost);
    if (gone) printf("       %d times the thread was not there any more\n", gone);
    check("looking at threads", going && !lost && !gone);
}

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM a, LPARAM b) {
    if (message == WM_APP) return LRESULT(a * 2 + b);
    return DefWindowProcW(window, message, a, b);
}

static int compareNumbers(const void* a, const void* b) { return *static_cast<const int*>(a) - *static_cast<const int*>(b); }

// The two halves of long registers, a third number and memory all at once.
__attribute__((target("avx2,fma"))) static bool longRegisters() {
    alignas(32) double numbers[8] = {1, 2, 3, 4, 5, 6, 7, 8}, out[4];
    __m256d sum = _mm256_setzero_pd();
    for (int n = 0; n < 1000; n++) sum = _mm256_fmadd_pd(_mm256_load_pd(numbers), _mm256_permute4x64_pd(_mm256_load_pd(numbers + 4), 0x1B), sum);
    _mm256_store_pd(out, sum);
    _mm256_zeroupper();
    return out[0] == 8000 && out[1] == 14000 && out[2] == 18000 && out[3] == 20000;
}

static bool hasLongRegisters() {
    int a[4];
    __cpuidex(a, 1, 0);
    if (!(a[2] >> 27 & 1) || !(a[2] >> 28 & 1) || !(a[2] >> 12 & 1)) return false;
    uint32_t low, high;
    asm volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
    __cpuidex(a, 7, 0);
    return (low & 6) == 6 && a[1] >> 5 & 1;
}

#ifdef _WIN64
// Garbage collectors stop a thread and look for what its registers lead to. Here one register alone has
// a number, while the thread runs code that nobody translated yet nearly all the time.
constexpr uint64_t HELD = 0x5EC0DE5AFE123457;
constexpr int PIECES = 1 << 16;
static uint8_t* pieces;

static DWORD WINAPI holding(void*) {
    while (!finish) {
        FlushInstructionCache(GetCurrentProcess(), pieces, PIECES * 16);
        const uint8_t *at = pieces, *const end = pieces + PIECES * 16;
        register uint64_t held __asm__("r13") = ~HELD;
        __asm__ volatile(R"(
            notq %%r13
        1:  callq *%%rsi
            addq $16, %%rsi
            cmpq %%rdi, %%rsi
            jne 1b
            notq %%r13
        )" : "+S"(at), "+r"(held) : "D"(end) : "rax", "cc", "memory");
        if (held != ~HELD) return 1;
    }
    return 0;
}

static void collecting() {
    pieces = static_cast<uint8_t*>(VirtualAlloc(nullptr, PIECES * 16, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    for (int n = 0; n < PIECES; n++) {
        const uint8_t gives[] = {0xB8, uint8_t(n), uint8_t(n >> 8), 0, 0, 0xC3};
        memcpy(pieces + n * 16, gives, sizeof(gives));
    }
    DWORD old;
    VirtualProtect(pieces, PIECES * 16, PAGE_EXECUTE_READ, &old);
    finish = false;
    const HANDLE thread = CreateThread(nullptr, 0, holding, nullptr, 0, nullptr);
    Sleep(50);
    constexpr int TIMES = 3000;
    int seen = 0;
    for (int n = 0; n < TIMES; n++) {
        CONTEXT context;
        context.ContextFlags = CONTEXT_FULL;
        SuspendThread(thread);
        GetThreadContext(thread, &context);
        seen += context.R13 == HELD;
        ResumeThread(thread);
        // Not always at the same moment of its work.
        for (int wait = 0; wait < n % 50 * 20; wait++) _mm_pause();
    }
    finish = true;
    DWORD result = 1;
    WaitForSingleObject(thread, 20000);
    GetExitCodeThread(thread, &result);
    CloseHandle(thread);
    printf("       the number in the register was seen %d of %d times\n", seen, TIMES);
    // Now and then it is between two rounds.
    check("what a stopped thread holds", !result && seen > TIMES / 100 * 97);
    VirtualFree(pieces, 0, MEM_RELEASE);
}

// They also reckon with how much of its stack a thread uses. Unity's thought that one was enormous whose
// code only counted, and collected no more until the memory was gone.
static char *volatile stackLow, *volatile stackHigh;
static volatile LONG64 counted;
static volatile bool arrived;

static DWORD WINAPI counting(void*) {
    const auto* const block = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    stackLow = static_cast<char*>(block->StackLimit);
    stackHigh = static_cast<char*>(block->StackBase);
    for (;;) counted = counted * 3 + 1;
}

static void elsewhere() {
    arrived = true;
    ExitThread(7);
}

static void stoppedCounting() {
    stackHigh = nullptr;
    arrived = false;
    const HANDLE thread = CreateThread(nullptr, 0, counting, nullptr, 0, nullptr);
    while (!stackHigh) Sleep(1);
    const auto isThere = [&](const CONTEXT& c) {
        MEMORY_BASIC_INFORMATION code;
        const char* const stack = reinterpret_cast<const char*>(c.Rsp);
        return stack >= stackLow - 65536 && stack < stackHigh && VirtualQuery(reinterpret_cast<const void*>(c.Rip), &code, sizeof(code)) &&
            code.AllocationBase == GetModuleHandleW(nullptr);
    };
    int right = 0;
    constexpr int TIMES = 200;
    CONTEXT context, again;
    for (int n = 0; n < TIMES; n++) {
        context.ContextFlags = again.ContextFlags = CONTEXT_FULL;
        SuspendThread(thread);
        const bool first = GetThreadContext(thread, &context);
        // Stopped twice it stays where it is.
        SuspendThread(thread);
        ResumeThread(thread);
        const bool second = GetThreadContext(thread, &again);
        right += first && second && isThere(context) && context.Rsp == again.Rsp && context.Rip == again.Rip && context.Rax == again.Rax;
        ResumeThread(thread);
        if (n % 8 == 0) Sleep(1);
    }
    printf("       the stack and the place of a thread were right %d of %d times\n", right, TIMES);
    check("the stack of a stopped thread", right == TIMES);
    // What a collector pays for each thread and round, whatever there is to collect.
    LARGE_INTEGER each, begun, now;
    QueryPerformanceFrequency(&each);
    QueryPerformanceCounter(&begun);
    for (int n = 0; n < 1000; n++) {
        SuspendThread(thread);
        GetThreadContext(thread, &context);
        ResumeThread(thread);
    }
    QueryPerformanceCounter(&now);
    printf("       to stop a thread, look at it and let it go on takes %.1f us\n", double(now.QuadPart - begun.QuadPart) * 1000 / double(each.QuadPart));

    SuspendThread(thread);
    context.ContextFlags = CONTEXT_FULL;
    GetThreadContext(thread, &context);
    context.Rip = reinterpret_cast<DWORD64>(elsewhere);
    context.Rsp = ((context.Rsp - 256) & ~15ull) - 8;
    const bool set = SetThreadContext(thread, &context);
    ResumeThread(thread);
    DWORD result = 0;
    const bool over = WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0;
    GetExitCodeThread(thread, &result);
    if (!over) TerminateThread(thread, 0);
    CloseHandle(thread);
    check("a stopped thread goes on elsewhere", set && over && arrived && result == 7);
}
#endif

int main() {
    // On a phone nobody sees what is printed: the device test reads this file.
    if (getenv("GAMEDECK_TEST_FILE")) freopen(getenv("GAMEDECK_TEST_FILE"), "w", stdout);
    setvbuf(stdout, nullptr, _IONBF, 0);
    char text[64];
    snprintf(text, sizeof(text), "%.6f %g %lld %s", 3.14159265358979, 1e100, 1234567890123456789ll, "words");
    check("printing numbers", !strcmp(text, "3.141593 1e+100 1234567890123456789 words"));
    volatile double x = 0.5;
    check("mathematics", std::fabs(std::sin(x) - 0.479425538604203) < 1e-14 && std::fabs(std::exp(x) - 1.6487212707001282) < 1e-14 &&
        std::fabs(std::atan2(x, 2) - 0.24497866312686414) < 1e-14 && std::fabs(std::pow(x, 3.5) - 0.08838834764831845) < 1e-14);
    bool good = false;
    try {
        std::vector<int> v(3);
        v.at(size_t(x * 20)) = 1;
    } catch (const std::out_of_range&) {
        good = true;
    }
    check("exceptions of C++", good);
    faults();
    changingCode();
    codeForThreads();
    codeBesideWrites();
    codeBesideNumbers();
    jumpNowhere();
    codeBeforeNumbers();
    threads();
    ring();
    told();
    unevenLocks();
    stopping();
    // Wine 11.16 itself crashes some of the 64-bit threads that are stopped. The one in the app does not.
    if (getenv("GAMEDECK_TEST_NO_LOOKING")) printf("       threads are not looked at here\n");
    else looking();
#ifdef _WIN64
    // This takes a Wine that asks the translator, as the one in the app does.
    if (getenv("GAMEDECK_TEST_STOPPED")) {
        collecting();
        stoppedCounting();
    }
#endif

    WNDCLASSW kind = {};
    kind.lpfnWndProc = procedure;
    kind.lpszClassName = L"test";
    kind.hInstance = GetModuleHandleW(nullptr);
    RegisterClassW(&kind);
    const HWND window = CreateWindowW(L"test", L"", 0, 0, 0, 10, 10, HWND_MESSAGE, nullptr, kind.hInstance, nullptr);
    good = window != nullptr;
    for (int n = 0; n < 1000; n++) good &= SendMessageW(window, WM_APP, WPARAM(n), 5) == n * 2 + 5;
    check("calls back from Windows", good);

    if (hasLongRegisters()) check("AVX", longRegisters());
    else printf("       no AVX here\n");

    std::vector<int> numbers(20000);
    uint32_t seed = 1;
    for (int& n : numbers) n = int((seed = seed * 1664525 + 1013904223) >> 8);
    qsort(numbers.data(), numbers.size(), sizeof(int), compareNumbers);
    good = true;
    for (size_t n = 1; n < numbers.size(); n++) good &= numbers[n - 1] <= numbers[n];
    check("sorting", good);

    char folder[MAX_PATH], file[MAX_PATH];
    GetTempPathA(sizeof(folder), folder);
    snprintf(file, sizeof(file), "%s\\cpu-test.txt", folder);
    FILE* f = fopen(file, "wb");
    if (f) {
        fwrite(numbers.data(), 4, numbers.size(), f);
        fclose(f);
    }
    std::vector<int> again(numbers.size());
    f = fopen(file, "rb");
    good = f && fread(again.data(), 4, again.size(), f) == again.size() && again == numbers;
    if (f) fclose(f);
    DeleteFileA(file);
    check("files", good);

    HMODULE const library = LoadLibraryA("winmm.dll");
    check("a library", library && GetProcAddress(library, "timeGetTime"));
    rooms();
#ifndef _WIN64
    places();
#endif
    // What ran is kept for the next time once the program is quiet for a moment.
    Sleep(2500);
    int about[4];
    __cpuid(about, 0x40000000);
    if (about[1] == 0x69766544) {
        __cpuid(about, 0x40000001);
        printf("       %d stretches were translated ahead\n", about[3]);
    }
    printf("%d failed\n", failures);
    return failures != 0;
}
