#include "cpu.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

#include "registers.h"
#include "system.h"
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

using system::Holding;

namespace {

using system::clean;

// One instruction is replaced at once, so another thread that runs it sees the old or the new.
void aim(uint32_t* site, const uint32_t* to) {
    __atomic_store_n(site, 0x14000000u | (uint32_t(to - site) & 0x03FFFFFF), __ATOMIC_RELEASE);
    clean(site, site + 1);
}

// The same for a branch on a condition, if it reaches that far.
bool aimBranch(uint32_t* branch, const uint32_t* to) {
    const ptrdiff_t distance = to - branch;
    if (distance < -(1 << 18) || distance >= 1 << 18) return false;
    __atomic_store_n(branch, (*branch & ~(0x7FFFFu << 5)) | (uint32_t(distance) & 0x7FFFF) << 5, __ATOMIC_RELEASE);
    clean(branch, branch + 1);
    return true;
}

constexpr uint64_t NOWHERE = ~0ull;

}  // namespace

struct Machine::Parts {
    struct Block {
        const uint32_t* code;
        uint64_t end;
        std::vector<Site> from;  // the jumps that lead straight here
    };
    struct Made {
        uint32_t from;  // words from the start of the room
        uint32_t firstMark;
        uint64_t pc;
    };
    // Memory for code, as large as a direct jump reaches. When it is full, everything starts anew
    // in another one, since threads may still be on their way through the old. They leave it at the
    // end of a stretch, so it is given back when the one after it is full as well.
    struct Room {
        uint32_t* start = nullptr;
        size_t size = 0;
        uint32_t* used = nullptr;
        std::vector<Made> made;  // all that was ever translated, in the order it lies in memory
        std::vector<Mark> marks;
        std::vector<Site> sites;

        ~Room() { if (start) system::giveCodeRoom(start, size); }
        bool holds(const void* at) const { return at >= start && at < start + size / 4; }

        // The instruction that a word of the code belongs to.
        const Mark* markOf(const uint32_t* at, uint64_t& pc) const {
            const uint32_t word = uint32_t(at - start);
            const auto next = std::upper_bound(made.begin(), made.end(), word, [](uint32_t w, const Made& m) { return w < m.from; });
            if (next == made.begin()) return nullptr;
            const Made& found = next[-1];
            const uint32_t last = next == made.end() ? uint32_t(marks.size()) : next->firstMark;
            const Mark* mark = nullptr;
            for (uint32_t n = found.firstMark; n < last && marks[n].word <= word - found.from; n++) mark = &marks[n];
            if (mark) pc = found.pc + mark->pc;
            return mark;
        }
    };

    Options options;
    Shared shared;
    Translator translator;
    system::Lock lock;
    std::map<uint64_t, Block> blocks;
    std::vector<std::unique_ptr<Room>> rooms;
    std::vector<std::unique_ptr<TableEntry[]>> tables;
    Counts counts;

    explicit Parts(const Options& given) : options(given), translator(options, shared) { newRoom(); }

    bool newRoom() {
        auto room = std::make_unique<Room>();
        room->size = options.room;
        room->start = system::takeCodeRoom(options.room);
        if (!room->start) return false;
        Assembler& a = translator;
        a.code = room->start;
        a.limit = room->start + options.room / 4;
        Translator::writeShared(a, shared);
        clean(room->start, a.code);
        blocks.clear();
        if (rooms.size() > 1) rooms.erase(rooms.begin());
        if (!rooms.empty()) for (const Site& site : rooms.back()->sites) part(site);
        for (const auto& table : tables) clear(table.get());
        rooms.push_back(std::move(room));
        return true;
    }

    Room* roomOf(const void* at) const {
        for (const auto& room : rooms) if (room->holds(at)) return room.get();
        return nullptr;
    }

    const uint32_t* translate(uint64_t key, uint64_t& end, bool once) {
        for (int tries = 0; tries < 2; tries++) {
            Room& room = *rooms.back();
            Assembler& a = translator;
            uint32_t* const first = a.code;
            const size_t known = room.sites.size();
            if (const uint32_t* code = translator.translate(key, room.sites, end, once)) {
                clean(first, a.code);
                room.made.push_back({uint32_t(code - room.start), uint32_t(room.marks.size()), key & ((1ull << Translator::TOP_AT) - 1)});
                room.marks.insert(room.marks.end(), translator.marks.begin(), translator.marks.end());
                counts.blocks++;
                counts.words += uint64_t(a.code - first);
                return code;
            }
            a.code = first;
            room.sites.resize(known);
            if (!newRoom()) return nullptr;
        }
        return nullptr;
    }

    // Stands in the place of a stretch where the program goes on in code that is not x86.
    const uint32_t* wayOut(uint64_t pc) {
        for (;;) {
            Assembler& a = translator;
            uint32_t* const first = a.code;
            a.full = false;
            a.movImm(PLACE, pc);
            a.movImm(BRIEF, uint64_t(options.leave));
            a.br(BRIEF);
            if (!a.full) {
                clean(first, a.code);
                return first;
            }
            a.code = first;
            if (!newRoom()) return nullptr;
        }
    }

    Block* find(uint64_t key) {
        const auto found = blocks.find(key);
        if (found != blocks.end()) return &found->second;
        uint64_t end = 0;
        if (options.leave && options.foreign(options.context, key & ((1ull << Translator::TOP_AT) - 1))) {
            const uint32_t* way = wayOut(key);
            return way ? &blocks.emplace(key, Block{way, key + 1, {}}).first->second : nullptr;
        }
        const uint32_t* code = translate(key, end, false);
        return code ? &blocks.emplace(key, Block{code, end, {}}).first->second : nullptr;
    }

    static TableEntry& entry(void* table, uint64_t key) { return static_cast<TableEntry*>(table)[key & ((1u << TABLE_BITS) - 1)]; }
    static void clear(TableEntry* table) {
        for (size_t n = 0; n < size_t(1) << TABLE_BITS; n++) __atomic_store_n(&table[n].pc, NOWHERE, __ATOMIC_RELAXED);
    }

    // Has a jump that went straight to another stretch ask for the way again.
    static void part(const Site& site) {
        aim(site.at, site.at + 1);
        if (site.branch) aimBranch(site.branch, site.at);
    }

    std::map<uint64_t, Block>::iterator drop(std::map<uint64_t, Block>::iterator at) {
        for (const Site& site : at->second.from) part(site);
        for (const auto& table : tables) {
            TableEntry& e = entry(table.get(), at->first);
            if (e.pc == at->first) __atomic_store_n(&e.pc, NOWHERE, __ATOMIC_RELAXED);
        }
        return blocks.erase(at);
    }
};

Machine::Machine(const Options& options) : parts(std::make_unique<Parts>(options)) {}
Machine::~Machine() = default;
bool Machine::ready() const { return !parts->rooms.empty(); }

Counts Machine::counts() const {
    Counts result = parts->counts;
    result.instructions = parts->translator.instructions;
    if (ready()) result.code = parts->rooms.back()->start;
    return result;
}

Stop Machine::run(State& state, uint64_t finish, bool stopped) {
    Parts& p = *parts;
    if (!state.table) {
        const Holding holding(p.lock);
        p.tables.push_back(std::make_unique<TableEntry[]>(size_t(1) << TABLE_BITS));
        state.table = p.tables.back().get();
        Parts::clear(p.tables.back().get());
    }
    bool link = false;
    for (;; stopped = false) {
        if (stopped) {
            if (state.stop != Stop::Link && state.stop != Stop::Lookup && state.stop != Stop::Stale) return state.stop;
            link = state.stop == Stop::Link;
        }
        if (state.pc == finish) return Stop::Finished;
        const uint64_t key = Translator::keyOf(state.pc, state.top);
        const void* code = nullptr;
        TableEntry& known = Parts::entry(state.table, key);
        if (state.once) {
            const Holding holding(p.lock);
            uint64_t end;
            code = p.translate(key, end, true);
            state.once = 0;
        } else if (!link && known.pc == key) {
            code = known.code;
        } else if (p.options.foreign && (state.top || !p.options.leave) && p.options.foreign(p.options.context, state.pc)) {
            return state.stop = Stop::Foreign;
        } else {
            const Holding holding(p.lock);
            if (Parts::Block* block = p.find(key)) {
                code = block->code;
                if (link) {
                    // The word behind the call that led here tells which jump it was. A direct one
                    // reaches only as far as the same room.
                    const auto* number = reinterpret_cast<const uint32_t*>(state.link);
                    Parts::Room* const room = p.roomOf(number);
                    if (room && room->holds(code)) {
                        const Site& site = room->sites[*number];
                        aim(site.at, block->code);
                        if (site.branch) aimBranch(site.branch, block->code);
                        block->from.push_back(site);
                    }
                }
                known.code = code;
                known.pc = key;
            }
        }
        if (!code) return Stop::Full;
        p.counts.entries++;
        p.shared.enter(&state, code);
        if (state.stop == Stop::Stale) {
            const Holding holding(p.lock);
            const auto found = p.blocks.find(Translator::keyOf(state.pc, state.top));
            if (found != p.blocks.end()) p.drop(found);
        } else if (state.stop != Stop::Link && state.stop != Stop::Lookup) {
            return state.stop;
        }
        link = state.stop == Stop::Link;
    }
}

bool Machine::holds(const void* at) const { return parts->roomOf(at); }

uint64_t Machine::instructionAt(const void* at) {
    const Holding holding(parts->lock);
    uint64_t pc = 0;
    if (const Parts::Room* room = parts->roomOf(at)) room->markOf(static_cast<const uint32_t*>(at), pc);
    return pc;
}

bool Machine::capture(State& state, const Registers& from) {
    Parts& p = *parts;
    // A helper finds the state saved, and its own place in the code next to it.
    const bool helping = state.helping;
    const auto* at = reinterpret_cast<const uint32_t*>(helping ? state.helping - 4 : from.pc);
    const Holding holding(p.lock);
    const Parts::Room* room = p.roomOf(at);
    if (!room) return false;
    uint64_t pc = 0;
    const Mark* mark = room->markOf(at, pc);
    if (!mark) return false;
    state.pc = pc;
    state.top = mark->top;
    if (helping) return true;
    for (int r = 0; r < 16; r++) state.gpr[r] = p.options.wide ? from.x[HOST[r]] : uint32_t(from.x[HOST[r]]);
    state.nzcv = mark->added ? from.nzcv ^ 1u << 29 : from.nzcv;
    state.parity = from.x[PARITY];
    state.adjust = from.x[ADJUST];
    memcpy(state.vector, from.v, sizeof(state.vector));
    for (int n = 0; n < 8; n++) memcpy(&state.media[n], from.v[MEDIA + n], 8);
    for (int n = 0; n < WAITERS; n++) {
        const uint32_t waiter = mark->waiting >> 6 * n & 63;
        if (waiter & 32) memcpy(state.vector[waiter & 15], from.v[WAITING + n], waiter & 16 ? 8 : 4);
    }
    return true;
}

void Machine::leave(State& state, Registers& registers) {
    const auto* frame = reinterpret_cast<const uint64_t*>(state.frame);
    for (int n = 0; n < 12; n++) registers.x[19 + n] = frame[n];
    for (int n = 0; n < 8; n++) memcpy(registers.v[8 + n], &frame[12 + n], 8);
    registers.sp = state.frame + ENTRY_FRAME;
    registers.pc = registers.x[30];
    state.helping = 0;
    state.stop = Stop::Lookup;
}

bool Machine::unaligned(void* at) {
    Parts& p = *parts;
    const Holding holding(p.lock);
    Parts::Room* const room = p.roomOf(at);
    if (!room) return false;
    auto* const word = static_cast<uint32_t*>(at);
    const uint32_t found = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    // Another thread may have been here first.
    if ((found & 0xFC000000) == 0x14000000) return true;
    const uint32_t kind = found & 0x3FFFFC00;
    const bool isLoad = kind == Assembler::LDAR || kind == Assembler::LDAPR, isStore = kind == Assembler::STLR;
    uint64_t pc = 0;
    const Mark* mark = room->markOf(word, pc);
    if ((!isLoad && !isStore) || !mark) return false;
    Assembler& a = p.translator;
    uint32_t* const aside = a.code;
    const Reg value = found & 31, base = found >> 5 & 31;
    if (room != p.rooms.back().get()) {
        // Nothing can be added to an old room, and soon nobody is there. The plain kind will do.
        __atomic_store_n(word, (isLoad ? 0x39400000u : 0x39000000u) | (found & 0xC0000000) | uint32_t(base) << 5 | value, __ATOMIC_RELEASE);
        clean(word, word + 1);
        return true;
    }
    a.full = false;
    if (isStore) a.barrier();
    if (isLoad) a.ldr(int(found >> 30), value, base);
    else a.str(int(found >> 30), value, base);
    if (isLoad) a.barrierAfterLoad();
    a.jump(word + 1);
    if (a.full) return false;
    Mark copy = *mark;
    copy.word = 0;
    room->made.push_back({uint32_t(aside - room->start), uint32_t(room->marks.size()), pc - copy.pc});
    room->marks.push_back(copy);
    clean(aside, a.code);
    aim(word, aside);
    return true;
}

void Machine::forgetThread(State& state) {
    const Holding holding(parts->lock);
    auto& tables = parts->tables;
    for (size_t n = 0; n < tables.size(); n++) {
        if (tables[n].get() != state.table) continue;
        tables.erase(tables.begin() + ptrdiff_t(n));
        break;
    }
    state.table = nullptr;
}

void Machine::forget(uint64_t from, uint64_t size) {
    Parts& p = *parts;
    const Holding holding(p.lock);
    // No stretch is longer than this.
    constexpr uint64_t LONGEST = 64 * 15;
    for (uint32_t top = 0; top < 8; top++) {
        auto at = p.blocks.lower_bound(Translator::keyOf(from > LONGEST ? from - LONGEST : 0, top));
        while (at != p.blocks.end() && at->first < Translator::keyOf(from + size, top)) {
            if (at->second.end <= Translator::keyOf(from, 0)) ++at;
            else at = p.drop(at);
        }
    }
}

}  // namespace cpu
