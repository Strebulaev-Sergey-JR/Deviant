#include "common.h"

#include <new>

namespace cpu {

namespace {

alignas(Machine) uint8_t machineRoom[sizeof(Machine)];
alignas(Pages) uint8_t pagesRoom[sizeof(Pages)];
alignas(Modules) uint8_t modulesRoom[sizeof(Modules)];
alignas(Places) uint8_t placesRoom[sizeof(Places)];
alignas(Watch) uint8_t watchRoom[sizeof(Watch)];
bool tellsOfAvx = false;

// How much memory the device has, in bytes, or 0 if nobody knows.
uint64_t allMemory() {
    alignas(8) uint32_t now[sizeof(SYSTEM_BASIC_INFORMATION) / 4];
    if (NtQuerySystemInformation(SystemBasicInformation, now, sizeof(now), nullptr)) return 0;
    // The third number is the size of a page, the fourth how many there are.
    return uint64_t(now[2]) * now[3];
}

}  // namespace

Machine& machine() { return *std::launder(reinterpret_cast<Machine*>(machineRoom)); }
Pages& pages() { return *std::launder(reinterpret_cast<Pages*>(pagesRoom)); }
Modules& modules() { return *std::launder(reinterpret_cast<Modules*>(modulesRoom)); }
Places& places() { return *std::launder(reinterpret_cast<Places*>(placesRoom)); }
Watch& watch() { return *std::launder(reinterpret_cast<Watch*>(watchRoom)); }

bool begin(bool wide, bool (*foreign)(void*, uint64_t), const void* leave) {
    new (pagesRoom) Pages(foreign);
    new (modulesRoom) Modules;
    new (placesRoom) Places;
    new (watchRoom) Watch;
    Options options;
    options.wide = wide;
    // The addresses of a 32-bit program are few, and it needs them itself.
    if (!wide) options.room = options.reach;
    options.spare = [](void*, size_t size) { return system::freeMemory() / 4 >= size; };
    // Much of what is translated ahead is never come to, so on a small device there is less of it.
    if (const uint64_t all = allMemory(); all && all / 128 < options.mostAhead) options.mostAhead = size_t(all / 128);
    options.strict = nt::isSet(L"GAMEDECK_CPU_STRICT", true);
    options.extras = system::extras();
    if (options.strict) facts.order = system::fastestOrder(options, options.extras.newer);
    facts.extras = options.extras;
    facts.strict = options.strict;
    facts.loads = options.loads;
    facts.stores = options.stores;
    facts.processors = nt::processors();
    options.read = [](void*, uint64_t from, uint8_t* to, size_t count, bool guess) { return pages().read(from, to, count, guess); };
    options.care = [](void*, uint64_t pc) { return pages().care(pc); };
    // Only a page that still is as it was in the file has the code that the list was made for.
    options.free = [](void*, uint64_t from, uint64_t to, uint64_t* bits) {
        if (pages().care(from) == Care::None && pages().care(to - 1) == Care::None) modules().free(from, to, bits);
    };
    options.constant = [](void*, uint64_t pc, uint64_t address) { return pages().care(pc) == Care::None && modules().isConstant(pc, address); };
    options.foreign = foreign;
    options.avx = tellsOfAvx = nt::isSet(L"GAMEDECK_CPU_AVX", false);
    options.leave = leave;
    options.likely = [](void*, Ran* to, size_t most) { return places().likely(to, most); };
    options.ran = [](void*, const Ran* from, size_t count) { places().ran(from, count); };
    options.news = modules().news();
    // Looking stops the busiest threads of the game, so it is done only when a report is to say more.
    if (nt::isSet(L"GAMEDECK_LOOK", false) || nt::isSet(L"GAMEDECK_TEST_WATCH", false)) {
        options.look = [](void*) { return watch().look(); };
    }
    new (machineRoom) Machine(options);
    return machine().ready();
}

bool hasFeature(uint32_t feature) {
    switch (feature) {
        case PF_COMPARE_EXCHANGE_DOUBLE: case PF_MMX_INSTRUCTIONS_AVAILABLE: case PF_XMMI_INSTRUCTIONS_AVAILABLE:
        case PF_RDTSC_INSTRUCTION_AVAILABLE: case PF_XMMI64_INSTRUCTIONS_AVAILABLE: case PF_SSE3_INSTRUCTIONS_AVAILABLE:
        case PF_NX_ENABLED: case PF_FASTFAIL_AVAILABLE: case PF_SSSE3_INSTRUCTIONS_AVAILABLE: case PF_SSE4_1_INSTRUCTIONS_AVAILABLE:
        case PF_SSE4_2_INSTRUCTIONS_AVAILABLE: case PF_RDTSCP_INSTRUCTION_AVAILABLE: return true;
        case PF_XSAVE_ENABLED: case PF_AVX_INSTRUCTIONS_AVAILABLE: case PF_AVX2_INSTRUCTIONS_AVAILABLE: return tellsOfAvx;
        default: return false;
    }
}

void describe(void* information, uint16_t architecture) {
    // An Intel processor of the sixth family, the same as CPUID tells.
    struct Information { uint16_t architecture, level, revision, processors; uint32_t features; };
    auto& i = *static_cast<Information*>(information);
    i.architecture = architecture;
    i.level = 6;
    i.revision = 0x0F00;
}

void changed(const void* at, uint64_t size) {
    if (!size) size = Pages::SIZE;
    machine().forget(uint64_t(at) & ~(Pages::SIZE - 1), size + Pages::SIZE, [&] {
        pages().drop(uint64_t(at), size);
        modules().drop(uint64_t(at), size);
    });
}

void protecting(const void* at, uint64_t size, bool after) {
    if (!size) size = Pages::SIZE;
    machine().forget(uint64_t(at) & ~(Pages::SIZE - 1), size + Pages::SIZE, [&] {
        pages().drop(uint64_t(at), size);
        pages().change(uint64_t(at), size, after);
    });
}

bool release(uint64_t address) {
    bool released = false;
    __atomic_fetch_add(&facts.writes, 1, __ATOMIC_RELAXED);
    machine().forget(address & ~(Pages::SIZE - 1), Pages::SIZE, [&] { released = pages().release(address); });
    return released;
}

// Of the memory around an address that was mapped or taken at once.
void allChanged(const void* at) {
    MEMORY_BASIC_INFORMATION info;
    auto* place = static_cast<const uint8_t*>(at);
    void* whole = nullptr;
    while (!NtQueryVirtualMemory(nt::PROCESS, place, 0, &info, sizeof(info), nullptr) && info.State != MEM_FREE) {
        if (!whole) whole = info.AllocationBase;
        if (info.AllocationBase != whole) break;
        changed(info.BaseAddress, info.RegionSize);
        place = static_cast<uint8_t*>(info.BaseAddress) + info.RegionSize;
    }
}

void forgetCode(const void* at, uint64_t size) {
    if (at) machine().forget(uint64_t(at), size);
    else machine().forget(0, 1ull << 48);
}

void complain(uint64_t pc) {
    uint64_t bytes = 0;
    pages().read(pc, reinterpret_cast<uint8_t*>(&bytes), 8);
    nt::say("cpu: an instruction that is not known at", pc);
    nt::say("cpu: its bytes, last first:", bytes);
}

}  // namespace cpu
