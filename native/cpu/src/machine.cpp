#include "cpu.h"

#include <algorithm>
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

void State::setVectorControl(uint32_t control) {
    vectorControl = control;
    const uint64_t flush = (control >> 15 | control >> 6) & 1;
    rounding = flush << 24 | uint64_t(control >> 13 & 1) << 23 | uint64_t(control >> 14 & 1) << 22;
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

    Block* find(uint64_t key) {
        const uint64_t pc = key & ((1ull << Translator::TOP_AT) - 1);
        const auto found = blocks.find(key);
        if (found != blocks.end()) return &found->second;
        Assembler& a = translator;
        uint32_t* const first = a.code;
        const size_t known = sites.size();
        uint64_t end = 0;
        const uint32_t* code = translator.translate(key, sites, end);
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
        return &blocks.emplace(key, Block{code, end, {}}).first->second;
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
            Parts::Block* block = p.find(Translator::keyOf(state.pc, state.top));
            if (!block) return Stop::Full;
            code = block->code;
            if (link) {
                // The word behind the call that led here tells which jump it was.
                const uint32_t number = *reinterpret_cast<const uint32_t*>(state.link);
                Parts::aim(p.sites[number].at, block->code);
                block->from.push_back(number);
            } else {
                p.entry(state, state.pc) = {Translator::keyOf(state.pc, state.top), code};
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
    const bool isLoad = (found & 0x3FFFFC00) == Assembler::LDAR || (found & 0x3FFFFC00) == Assembler::LDAPR, isStore = (found & 0x3FFFFC00) == Assembler::STLR;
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
    for (uint32_t top = 0; top < 8; top++) {
        auto at = p.blocks.lower_bound(Translator::keyOf(from > LONGEST ? from - LONGEST : 0, top));
        while (at != p.blocks.end() && at->first < Translator::keyOf(from + size, top)) {
            if (at->second.end <= from) {
                ++at;
                continue;
            }
            for (const uint32_t number : at->second.from) Parts::aim(p.sites[number].at, p.sites[number].at + 1);
            at = p.blocks.erase(at);
        }
    }
    if (state.table) Parts::empty(static_cast<TableEntry*>(state.table));
}

}  // namespace cpu
