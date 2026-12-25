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

constexpr uint64_t NOWHERE = ~0ull, PAGE = 0x1000;
constexpr size_t TABLE_SIZE = sizeof(TableEntry) << TABLE_BITS;

}  // namespace

struct Machine::Parts {
    // A stretch. The numbers of others start at 1, so that 0 is none.
    struct Block {
        uint64_t key;
        uint32_t length;  // of the program's code
        uint32_t from;    // the first of the jumps that lead straight here
        uint32_t next;    // the one before it that starts in the same page
    };
    struct Way {
        Site site;
        uint32_t next;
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
    std::vector<Block> blocks;
    std::vector<Way> ways;
    uint32_t freeBlock = 0, freeWay = 0;
    std::map<uint64_t, uint32_t> pages;  // the last stretch that starts in each page
    uint64_t lastPage = NOWHERE;
    uint32_t* lastOfPage = nullptr;

    // Where the code of each stretch is. Threads look into this list at any time. An entry stays
    // with its key for good, and only its code goes when the stretch is dropped. A list that was
    // replaced has no code left, and is kept for those who are still looking.
    std::unique_ptr<uint64_t[]> list;
    std::vector<uint32_t> numbers;  // of the stretches, in the order of the list
    std::vector<std::unique_ptr<uint64_t[]>> oldLists, olderLists;
    size_t taken = 0;
    std::vector<std::unique_ptr<Room>> rooms;
    std::vector<TableEntry*> tables;  // of the threads
    Counts counts;

    explicit Parts(const Options& given) : options(given), translator(options, shared) { newRoom(); }
    ~Parts() { for (TableEntry* table : tables) system::giveRoom(table, TABLE_SIZE); }

    bool newRoom() {
        auto room = std::make_unique<Room>();
        room->size = options.room;
        room->start = system::takeCodeRoom(options.room);
        if (!room->start) return false;
        Assembler& a = translator;
        a.code = room->start;
        a.limit = room->start + options.room / 4;
        a.full = false;  // it was the old room that had no place left
        Translator::writeShared(a, shared);
        clean(room->start, a.code);
        blocks.clear();
        ways.clear();
        pages.clear();
        freeBlock = freeWay = 0;
        lastPage = NOWHERE;
        olderLists = std::move(oldLists);
        oldLists.clear();
        newList(list ? numbers.size() : 1 << 12);
        if (rooms.size() > 1) rooms.erase(rooms.begin());
        if (!rooms.empty()) for (const Site& site : rooms.back()->sites) part(site);
        for (TableEntry* table : tables) clear(table);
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

    static uint64_t addressOf(uint64_t key) { return key & ((1ull << Translator::TOP_AT) - 1); }
    static TableEntry* entries(uint64_t* list) { return reinterpret_cast<TableEntry*>(list + 2); }
    static const TableEntry* entries(const uint64_t* list) { return reinterpret_cast<const TableEntry*>(list + 2); }

    // Makes an empty list the one to use. What was in the other is gone.
    void newList(size_t size) {
        auto next = std::make_unique<uint64_t[]>(2 + 2 * (size + NEARBY));
        next[0] = uint64_t(64 - __builtin_ctzll(size));
        for (size_t n = 0; n < size + NEARBY; n++) entries(next.get())[n].pc = NOWHERE;
        const size_t before = numbers.size();
        list.swap(next);
        numbers.assign(size, 0);
        taken = 0;
        __atomic_store_n(&shared.list, list.get(), __ATOMIC_RELEASE);
        if (!next) return;
        for (size_t n = 0; n < before; n++) __atomic_store_n(&entries(next.get())[n].code, nullptr, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        oldLists.push_back(std::move(next));
    }

    // The place of a key in the list, or the free one where it belongs.
    size_t placeOf(uint64_t key) const {
        size_t at = key * HASH >> list[0];
        for (const TableEntry* e = entries(list.get()); e[at].pc != key && e[at].pc != NOWHERE;) at = (at + 1) & (numbers.size() - 1);
        return at;
    }

    // The code of a stretch, if there is any. This one may be asked without the lock.
    const void* ready(uint64_t key) const {
        const uint64_t* const now = __atomic_load_n(&shared.list, __ATOMIC_ACQUIRE);
        const TableEntry* const e = entries(now) + (key * HASH >> now[0]);
        for (int n = 0; n < NEARBY; n++) {
            if (__atomic_load_n(&e[n].pc, __ATOMIC_ACQUIRE) == key) return __atomic_load_n(&e[n].code, __ATOMIC_ACQUIRE);
        }
        return nullptr;
    }

    void enlist(uint64_t key, const void* code, uint32_t number) {
        const size_t at = placeOf(key);
        TableEntry& e = entries(list.get())[at];
        numbers[at] = number;
        taken += e.pc == NOWHERE;
        __atomic_store_n(&e.code, code, __ATOMIC_RELEASE);
        __atomic_store_n(&e.pc, key, __ATOMIC_RELEASE);
    }

    // Adds a stretch and returns its number.
    uint32_t add(uint64_t key, const uint32_t* code, uint64_t length) {
        if (2 * (taken + 1) > numbers.size()) {
            struct Kept { uint64_t key; const void* code; uint32_t number; };
            std::vector<Kept> kept;
            const TableEntry* const e = entries(list.get());
            for (size_t n = 0; n < numbers.size(); n++) if (e[n].code) kept.push_back({e[n].pc, e[n].code, numbers[n]});
            // Those that are gone take no place in the new one.
            newList(numbers.size() * (kept.size() * 4 > numbers.size() ? 2 : 1));
            for (const Kept& k : kept) enlist(k.key, k.code, k.number);
        }
        if (!freeBlock) {
            blocks.push_back({0, 0, 0, 0});
            freeBlock = uint32_t(blocks.size());
        }
        const uint32_t number = freeBlock;
        Block& block = blocks[number - 1];
        freeBlock = block.next;
        // Most stretches are in the same page as the one before.
        const uint64_t page = addressOf(key) / PAGE;
        if (page != lastPage) {
            lastPage = page;
            lastOfPage = &pages[page];
        }
        block = {key, uint32_t(length), 0, *lastOfPage};
        *lastOfPage = number;
        enlist(key, code, number);
        return number;
    }

    // The number of a stretch, which is translated if it was not yet. 0 if there is no room.
    uint32_t find(uint64_t key) {
        const size_t at = placeOf(key);
        if (entries(list.get())[at].code) return numbers[at];
        const uint64_t pc = addressOf(key);
        uint64_t end = pc + 1;
        const uint32_t* const code = options.leave && options.foreign(options.context, pc) ? wayOut(key) : translate(key, end, false);
        return code ? add(key, code, end - pc) : 0;
    }

    const uint32_t* codeOf(uint32_t number) const {
        return static_cast<const uint32_t*>(entries(list.get())[placeOf(blocks[number - 1].key)].code);
    }

    void lead(const Site& site, uint32_t number) {
        if (!freeWay) {
            ways.push_back({{}, 0});
            freeWay = uint32_t(ways.size());
        }
        const uint32_t way = freeWay;
        freeWay = ways[way - 1].next;
        ways[way - 1] = {site, blocks[number - 1].from};
        blocks[number - 1].from = way;
    }

    static TableEntry& entry(void* table, uint64_t key) { return static_cast<TableEntry*>(table)[key & ((1u << TABLE_BITS) - 1)]; }
    // Zeros are nobody's key anywhere but in the first place, where a key of 0 belongs. So a new table
    // is as good as empty, and a thread that runs little code has only a little of it in memory.
    static TableEntry* newTable() {
        auto* const table = static_cast<TableEntry*>(system::takeRoom(TABLE_SIZE));
        table[0].pc = NOWHERE;
        return table;
    }
    static void clear(TableEntry* table) {
        for (size_t n = 0; n < size_t(1) << TABLE_BITS; n++) {
            if (__atomic_load_n(&table[n].pc, __ATOMIC_RELAXED)) __atomic_store_n(&table[n].pc, NOWHERE, __ATOMIC_RELAXED);
        }
    }

    // Has a jump that went straight to another stretch ask for the way again.
    static void part(const Site& site) {
        aim(site.at, site.at + 1);
        if (site.branch) aimBranch(site.branch, site.at);
    }

    // Drops the stretches that have something of the program's code from here to there.
    void drop(uint64_t from, uint64_t to) {
        // No stretch is longer than this.
        constexpr uint64_t LONGEST = 64 * 15;
        auto page = pages.lower_bound((from > LONGEST ? from - LONGEST : 0) / PAGE);
        for (; page != pages.end() && page->first * PAGE < to; ++page) {
            for (uint32_t* link = &page->second; *link;) {
                const uint32_t number = *link;
                Block& block = blocks[number - 1];
                const uint64_t pc = addressOf(block.key);
                if (pc >= to || pc + block.length <= from) {
                    link = &block.next;
                    continue;
                }
                *link = block.next;
                forget(block.key);
                while (block.from) {
                    const uint32_t way = block.from;
                    part(ways[way - 1].site);
                    block.from = ways[way - 1].next;
                    ways[way - 1].next = freeWay;
                    freeWay = way;
                }
                block.next = freeBlock;
                freeBlock = number;
            }
        }
    }

    void forget(uint64_t key) {
        __atomic_store_n(&entries(list.get())[placeOf(key)].code, nullptr, __ATOMIC_RELAXED);
        // A thread that just found it there notes that down first and then looks once more.
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        for (TableEntry* table : tables) {
            TableEntry& e = entry(table, key);
            if (__atomic_load_n(&e.pc, __ATOMIC_RELAXED) == key) __atomic_store_n(&e.pc, NOWHERE, __ATOMIC_RELAXED);
        }
    }

    // The code of a stretch that is known already, noted down for this thread.
    const void* note(TableEntry& known, uint64_t key) {
        const void* const code = ready(key);
        if (!code) return nullptr;
        known.code = code;
        __atomic_store_n(&known.pc, key, __ATOMIC_RELEASE);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if (ready(key) == code) return code;
        __atomic_store_n(&known.pc, NOWHERE, __ATOMIC_RELAXED);
        return nullptr;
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
        p.tables.push_back(Parts::newTable());
        state.table = p.tables.back();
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
        } else if (link || !(code = p.note(known, key))) {
            const Holding holding(p.lock);
            if (const uint32_t number = p.find(key)) {
                const uint32_t* const start = p.codeOf(number);
                code = start;
                if (link) {
                    // The word behind the call that led here tells which jump it was. A direct one
                    // reaches only as far as the same room.
                    const auto* jump = reinterpret_cast<const uint32_t*>(state.link);
                    Parts::Room* const room = p.roomOf(jump);
                    if (room && room->holds(code)) {
                        const Site& site = room->sites[*jump];
                        aim(site.at, start);
                        if (site.branch) aimBranch(site.branch, start);
                        p.lead(site, number);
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
            p.drop(state.pc, state.pc + 1);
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
        if (tables[n] != state.table) continue;
        system::giveRoom(tables[n], TABLE_SIZE);
        tables.erase(tables.begin() + ptrdiff_t(n));
        break;
    }
    state.table = nullptr;
}

void Machine::forget(uint64_t from, uint64_t size) {
    Parts& p = *parts;
    const Holding holding(p.lock);
    p.drop(from, from + size);
}

}  // namespace cpu
