#include "cpu.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "translator.h"

namespace cpu {

// ---- Flags as x86 keeps them ----

uint32_t State::flags() const {
    uint32_t result = 0x202;
    result |= (nzcv >> 29 & 1) ^ 1;
    result |= uint32_t(!__builtin_parity(uint32_t(parity) & 0xFF)) << 2;
    result |= uint32_t(adjust >> 4 & 1) << 4;
    result |= (nzcv >> 30 & 1) << 6;
    result |= (nzcv >> 31) << 7;
    result |= uint32_t(direction < 0) << 10;
    result |= (nzcv >> 28 & 1) << 11;
    return result;
}

void State::setFlags(uint32_t flags) {
    nzcv = (~flags & 1) << 29 | (flags >> 6 & 1) << 30 | (flags >> 7 & 1) << 31 | (flags >> 11 & 1) << 28;
    parity = ~flags >> 2 & 1;
    adjust = flags & 16;
    direction = flags & 0x400 ? -1 : 1;
}

// ---- The parts of x86 too rare to be written out in place ----

void helpFlagsToStack(State* state, uint32_t size) {
    const uint64_t flags = state->flags();
    state->gpr[4] -= size;
    memcpy(reinterpret_cast<void*>(state->gpr[4]), &flags, size);
}

void helpFlagsFromStack(State* state, uint32_t size) {
    uint64_t flags = 0;
    memcpy(&flags, reinterpret_cast<const void*>(state->gpr[4]), size);
    state->gpr[4] += size;
    state->setFlags(uint32_t(flags));
}

void helpLoadAh(State* state, uint32_t) {
    state->gpr[0] = (state->gpr[0] & ~0xFF00ull) | uint64_t(uint8_t(state->flags())) << 8;
}

void helpStoreAh(State* state, uint32_t) {
    state->setFlags((state->flags() & ~0xFFu) | (state->gpr[0] >> 8 & 0xFF));
}

void helpRotateThroughCarry(State* state, uint32_t sizeAndDirection) {
    const int size = sizeAndDirection & 0xFF, bits = 8 * size;
    const bool right = sizeAndDirection >> 8;
    const uint64_t mask = size == 8 ? ~0ull : (1ull << bits) - 1;
    uint64_t value = state->argument[0] & mask;
    const int count = int(state->argument[1] & (size == 8 ? 63 : 31)) % (bits + 1);
    uint32_t flags = state->flags();
    bool carry = flags & 1;
    for (int n = 0; n < count; n++) {
        if (right) {
            const bool out = value & 1;
            value = value >> 1 | uint64_t(carry) << (bits - 1);
            carry = out;
        } else {
            const bool out = value >> (bits - 1) & 1;
            value = (value << 1 | uint64_t(carry)) & mask;
            carry = out;
        }
    }
    if (count) {
        const bool top = value >> (bits - 1) & 1, below = value >> (bits - 2) & 1;
        const bool overflow = right ? top != below : top != carry;
        flags = (flags & ~0x801u) | uint32_t(carry) | uint32_t(overflow) << 11;
        state->setFlags(flags);
    }
    state->result = value;
}

void helpDivide(State* state, uint32_t isSigned) {
    const unsigned __int128 whole = (unsigned __int128)state->gpr[2] << 64 | state->gpr[0];
    const uint64_t by = state->argument[0];
    state->fault = 1;
    if (!by) return;
    if (isSigned) {
        const bool negative = state->gpr[2] >> 63, negativeBy = by >> 63;
        const unsigned __int128 size = negative ? -whole : whole;
        const uint64_t sizeBy = negativeBy ? 0 - by : by;
        const unsigned __int128 quotient = size / sizeBy;
        const uint64_t rest = uint64_t(size % sizeBy);
        const uint64_t largest = (1ull << 63) - (negative == negativeBy);
        if (quotient > largest) return;
        state->gpr[0] = negative != negativeBy ? 0 - uint64_t(quotient) : uint64_t(quotient);
        state->gpr[2] = negative ? 0 - rest : rest;
    } else {
        if (state->gpr[2] >= by) return;
        state->gpr[0] = uint64_t(whole / by);
        state->gpr[2] = uint64_t(whole % by);
    }
    state->fault = 0;
}

void helpCpuId(State* state, uint32_t wide) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    // Tells only of what is really here: the time stamp, both paired exchanges, conditional moves
    // and counting of bits.
    switch (uint32_t(state->gpr[0])) {
        case 0: a = 1; b = 0x756E6547; d = 0x49656E69; c = 0x6C65746E; break;
        case 1: a = 0x000006F0; c = (wide ? 1u << 13 : 0) | 1u << 23; d = 1u << 4 | 1u << 8 | 1u << 15; break;
        case 0x80000000: a = 0x80000001; break;
        case 0x80000001: c = 1u << 5; d = wide ? 1u << 29 : 0; break;
    }
    state->gpr[0] = a;
    state->gpr[3] = b;
    state->gpr[1] = c;
    state->gpr[2] = d;
}

void helpTimeStamp(State* state, uint32_t) {
    const uint64_t now = uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
    state->gpr[0] = uint32_t(now);
    state->gpr[2] = now >> 32;
}

// ---- The runner ----

struct Machine::Parts {
    struct Block {
        const uint32_t* code;
        uint64_t end;
        std::vector<uint32_t> from;  // the jumps that lead straight here
    };

    Options options;
    Shared shared;
    Translator translator;
    uint32_t* room = nullptr;
    std::mutex mutex;
    std::map<uint64_t, Block> blocks;
    // Everything that was ever translated, in the order it lies in memory.
    struct Made {
        uint32_t from;  // words from the start of the room
        uint32_t firstMark;
        uint64_t pc;
    };
    std::vector<Made> made;
    std::vector<Mark> marks;
    std::vector<Site> sites;
    std::vector<std::unique_ptr<TableEntry[]>> tables;
    Counts counts;

    explicit Parts(const Options& given) : options(given), translator(options, shared) {
#ifdef _WIN32
        room = static_cast<uint32_t*>(VirtualAlloc(nullptr, options.room, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
#else
        void* at = mmap(nullptr, options.room, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        room = at == MAP_FAILED ? nullptr : static_cast<uint32_t*>(at);
#endif
        if (!room) return;
        Assembler& a = translator;
        a.code = room;
        a.limit = room + options.room / 4;
        Translator::writeShared(a, shared);
        clean(room, a.code);
    }

    ~Parts() {
        if (!room) return;
#ifdef _WIN32
        VirtualFree(room, 0, MEM_RELEASE);
#else
        munmap(room, options.room);
#endif
    }

    static void clean(uint32_t* from, uint32_t* to) {
        __builtin___clear_cache(reinterpret_cast<char*>(from), reinterpret_cast<char*>(to));
    }

    // One instruction is replaced at once, so another thread that runs it sees the old or the new.
    static void aim(uint32_t* site, const uint32_t* to) {
        __atomic_store_n(site, 0x14000000u | (uint32_t(to - site) & 0x03FFFFFF), __ATOMIC_RELEASE);
        clean(site, site + 1);
    }

    Block* find(uint64_t pc) {
        const auto found = blocks.find(pc);
        if (found != blocks.end()) return &found->second;
        Assembler& a = translator;
        uint32_t* const first = a.code;
        const size_t known = sites.size();
        uint64_t end = 0;
        const uint32_t* code = translator.translate(pc, sites, end);
        if (!code) {
            a.code = first;
            sites.resize(known);
            return nullptr;
        }
        clean(first, a.code);
        made.push_back({uint32_t(code - room), uint32_t(marks.size()), pc});
        marks.insert(marks.end(), translator.marks.begin(), translator.marks.end());
        counts.blocks++;
        counts.words += uint64_t(a.code - first);
        return &blocks.emplace(pc, Block{code, end, {}}).first->second;
    }

    uint64_t instructionAt(const uint32_t* at) const {
        const uint32_t word = uint32_t(at - room);
        const auto next = std::upper_bound(made.begin(), made.end(), word, [](uint32_t w, const Made& m) { return w < m.from; });
        if (next == made.begin()) return 0;
        const Made& found = next[-1];
        const uint32_t last = next == made.end() ? uint32_t(marks.size()) : next->firstMark;
        uint32_t pc = 0;
        for (uint32_t n = found.firstMark; n < last && marks[n].word <= word - found.from; n++) pc = marks[n].pc;
        return found.pc + pc;
    }

    TableEntry& entry(State& state, uint64_t pc) {
        return static_cast<TableEntry*>(state.table)[pc & ((1u << TABLE_BITS) - 1)];
    }

    static void empty(TableEntry* table) {
        for (size_t n = 0; n < size_t(1) << TABLE_BITS; n++) table[n] = {~0ull, nullptr};
    }
};

Machine::Machine(const Options& options) : parts(std::make_unique<Parts>(options)) {}
Machine::~Machine() = default;
bool Machine::ready() const { return parts->room; }

Counts Machine::counts() const {
    Counts result = parts->counts;
    result.instructions = parts->translator.instructions;
    return result;
}

Stop Machine::run(State& state, uint64_t finish) {
    Parts& p = *parts;
    if (!state.table) {
        const std::lock_guard<std::mutex> lock(p.mutex);
        p.tables.push_back(std::make_unique<TableEntry[]>(size_t(1) << TABLE_BITS));
        state.table = p.tables.back().get();
        Parts::empty(p.tables.back().get());
    }
    bool link = false;
    for (;;) {
        if (state.pc == finish) return Stop::Finished;
        const void* code;
        {
            const std::lock_guard<std::mutex> lock(p.mutex);
            Parts::Block* block = p.find(state.pc);
            if (!block) return Stop::Full;
            code = block->code;
            if (link) {
                // The word behind the call that led here tells which jump it was.
                const uint32_t number = *reinterpret_cast<const uint32_t*>(state.link);
                Parts::aim(p.sites[number].at, block->code);
                block->from.push_back(number);
            } else {
                p.entry(state, state.pc) = {state.pc, code};
            }
        }
        p.shared.enter(&state, code);
        if (state.stop != Stop::Link && state.stop != Stop::Lookup) return state.stop;
        link = state.stop == Stop::Link;
    }
}

bool Machine::holds(const void* at) const {
    const auto* word = static_cast<const uint32_t*>(at);
    return word >= parts->room && word < parts->room + parts->options.room / 4;
}

uint64_t Machine::instructionAt(const void* at) {
    const std::lock_guard<std::mutex> lock(parts->mutex);
    return parts->instructionAt(static_cast<const uint32_t*>(at));
}

bool Machine::unaligned(void* at) {
    Parts& p = *parts;
    const std::lock_guard<std::mutex> lock(p.mutex);
    auto* const word = static_cast<uint32_t*>(at);
    const uint32_t found = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    // Another thread may have been here first.
    if ((found & 0xFC000000) == 0x14000000) return true;
    const bool isLoad = (found & 0x3FFFFC00) == Assembler::LDAR, isStore = (found & 0x3FFFFC00) == Assembler::STLR;
    if (!isLoad && !isStore) return false;
    Assembler& a = p.translator;
    uint32_t* const aside = a.code;
    const Reg value = found & 31, base = found >> 5 & 31;
    a.full = false;
    if (isStore) a.barrier();
    if (isLoad) a.ldr(int(found >> 30), value, base);
    else a.str(int(found >> 30), value, base);
    if (isLoad) a.barrierAfterLoad();
    a.jump(word + 1);
    if (a.full) return false;
    p.made.push_back({uint32_t(aside - p.room), uint32_t(p.marks.size()), p.instructionAt(word)});
    Parts::clean(aside, a.code);
    Parts::aim(word, aside);
    return true;
}

void Machine::forget(State& state, uint64_t from, uint64_t size) {
    Parts& p = *parts;
    const std::lock_guard<std::mutex> lock(p.mutex);
    // No stretch is longer than this.
    constexpr uint64_t LONGEST = 64 * 15;
    auto at = p.blocks.lower_bound(from > LONGEST ? from - LONGEST : 0);
    while (at != p.blocks.end() && at->first < from + size) {
        if (at->second.end <= from) {
            ++at;
            continue;
        }
        for (const uint32_t number : at->second.from) Parts::aim(p.sites[number].at, p.sites[number].at + 1);
        at = p.blocks.erase(at);
    }
    if (state.table) Parts::empty(static_cast<TableEntry*>(state.table));
}

}  // namespace cpu
