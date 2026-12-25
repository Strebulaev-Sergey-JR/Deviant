#include "cpu.h"

#include <cstring>
#include <map>
#include <utility>
#include <vector>

#include "registers.h"
#include "rows.h"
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
void replace(uint32_t* at, uint32_t word) {
    __atomic_store_n(at, word, __ATOMIC_RELEASE);
    clean(at, at + 1);
}
void aim(uint32_t* site, const uint32_t* to) { replace(site, Assembler::jumpFrom(site, to)); }

// The same for a branch on a condition, if it reaches that far. Otherwise it stays as it is.
uint32_t branchFrom(const uint32_t* branch, const uint32_t* to) {
    const ptrdiff_t distance = to - branch;
    if (distance < -(1 << 18) || distance >= 1 << 18) return *branch;
    return (*branch & ~(0x7FFFFu << 5)) | (uint32_t(distance) & 0x7FFFF) << 5;
}

constexpr uint64_t NOWHERE = ~0ull, PAGE = 0x1000;
constexpr size_t TABLE_SIZE = sizeof(TableEntry) << TABLE_BITS;
// Behind the table of a thread lies its ring of calls. What comes after that is never written to, and
// no return address looks like that.
constexpr size_t THREAD_SIZE = TABLE_SIZE + 5 * RING;
uint64_t endOfRing(const void* table) { return ((uint64_t(table) + TABLE_SIZE + 2 * RING - 1) & ~(2ull * RING - 1)) + 2 * RING; }

}  // namespace

struct Machine::Parts {
    // A stretch. The numbers of others start at 1, so that 0 is none.
    struct Block {
        uint64_t key;
        uint32_t length : 16;  // of the program's code
        uint32_t ahead : 8;    // Translator::ahead
        uint32_t care : 2;
        // Its first word leads back to the runner, for the program's code may have changed. Whoever
        // comes, by whatever way, brings about another look at that. If nothing changed after all,
        // the first word returns to its place, and all is as before.
        uint32_t resting : 1;
        uint32_t worn : 1;  // it rests, and is to be made anew in any case
        uint32_t from;      // the first of the jumps that lead straight here
        uint32_t next;      // the one before it that starts in the same page
        uint32_t code;      // words from the start of the room
    };
    // A jump of a room. Places are words from its start, where no jump is.
    struct Jump {
        uint32_t at, branch;  // CALLS in place of a branch if it is a call
        uint32_t next;  // the next that leads to the same stretch, LAST, or 0 if it leads nowhere yet
    };
    static constexpr uint32_t LAST = ~0u, CALLS = ~0u;
    struct Made {
        uint32_t from;  // words from the start of the room
        uint32_t firstMark;
        uint64_t pc;
    };

    // What is known of every single instruction, so it is kept short. Mostly a byte says how much
    // further the instruction and its code are than the last one, and that all else is the same.
    class Marks {
    public:
        uint32_t end() const { return uint32_t(bytes.size()); }
        void add(const std::vector<Mark>& marks) {
            Mark last{};
            for (const Mark& mark : marks) {
                const uint32_t words = mark.word - last.word, length = mark.pc - last.pc;
                const bool same = mark.top == last.top && mark.added == last.added && mark.waiting == last.waiting;
                if (same && mark.pc >= last.pc && length < 16 && words < 256) {
                    if (words < 8) {
                        bytes.add(uint8_t(words << 4 | length));
                    } else {
                        bytes.add(uint8_t(LONGER | length));
                        bytes.add(uint8_t(words));
                    }
                } else {
                    bytes.add(WHOLE);
                    uint64_t all;
                    memcpy(&all, &mark, 8);
                    for (int n = 0; n < 7; n++) bytes.add(uint8_t(all >> 8 * n));
                }
                last = mark;
            }
        }
        // The last one before `end` that is not behind the word. The first is at `from`.
        bool find(uint32_t from, uint32_t end, uint32_t word, Mark& found) const {
            Mark mark{};
            bool any = false;
            while (from < end) {
                const uint8_t first = bytes[from++];
                if (first < LONGER) {
                    mark.word += first >> 4;
                    mark.pc += first & 15;
                } else if (first < WHOLE) {
                    mark.word += bytes[from++];
                    mark.pc += first & 15;
                } else {
                    uint64_t all = 0;
                    for (int n = 0; n < 7; n++) all |= uint64_t(bytes[from++]) << 8 * n;
                    memcpy(&mark, &all, 8);
                }
                if (mark.word > word) break;
                found = mark;
                any = true;
            }
            return any;
        }

    private:
        static_assert(sizeof(Mark) == 8);
        static constexpr uint8_t LONGER = 0x80, WHOLE = 0xC0;
        Row<uint8_t> bytes;
    };
    // Memory for code, as large as a direct jump reaches. When it is full, everything starts anew
    // in another one, since threads may still be on their way through the old. They leave it at the
    // end of a stretch, so it is given back when the one after it is full as well.
    struct Room {
        const uint32_t *link = nullptr, *linkCall = nullptr;  // as in Shared
        uint32_t* start = nullptr;
        size_t size = 0;
        uint32_t* used = nullptr;
        Row<Made> made;  // all that was ever translated, in the order it lies in memory
        Marks marks;
        Row<Jump> jumps;

        ~Room() { if (start) system::giveCodeRoom(start, size); }
        bool holds(const void* at) const { return at >= start && at < start + size / 4; }

        // The instruction that a word of the code belongs to.
        bool markOf(const uint32_t* at, Mark& mark, uint64_t& pc) const {
            const uint32_t word = uint32_t(at - start);
            size_t low = 0, high = made.size();
            while (low < high) {
                const size_t middle = (low + high) / 2;
                if (made[middle].from <= word) low = middle + 1;
                else high = middle;
            }
            if (!low) return false;
            const Made& found = made[low - 1];
            const uint32_t end = low == made.size() ? marks.end() : made[low].firstMark;
            if (!marks.find(found.firstMark, end, word - found.from, mark)) return false;
            pc = found.pc + mark.pc;
            return true;
        }

        // Has a jump go straight to where it leads. Some code `runs` already, and some was only just written.
        void join(const Jump& jump, const uint32_t* to, bool runs) const {
            uint32_t *const at = start + jump.at, *const branch = start + jump.branch;
            const uint32_t word = jump.branch == CALLS ? Assembler::callFrom(at, to) : Assembler::jumpFrom(at, to);
            const bool branches = jump.branch && jump.branch != CALLS;
            if (runs) {
                replace(at, word);
                if (branches) replace(branch, branchFrom(branch, to));
            } else {
                *at = word;
                if (branches) *branch = branchFrom(branch, to);
            }
        }
        // Has it ask for the way again.
        void part(const Jump& jump) const {
            uint32_t *const at = start + jump.at, *const branch = start + jump.branch;
            replace(at, Assembler::callFrom(at, jump.branch == CALLS ? linkCall : link));
            if (jump.branch && jump.branch != CALLS) replace(branch, branchFrom(branch, at));
        }
        // The number of the jump at a place, where there is one. They lie there in order.
        size_t jumpAt(const uint32_t* at) const {
            const uint32_t word = uint32_t(at - start);
            size_t low = 0, high = jumps.size();
            while (low < high) {
                const size_t middle = (low + high) / 2;
                if (jumps[middle].at < word) low = middle + 1;
                else high = middle;
            }
            return low;
        }
    };

    Options options;
    Shared shared;
    Translator translator;
    system::Lock lock;
    Row<Block> blocks;
    uint32_t freeBlock = 0;
    std::map<uint64_t, uint32_t> pages;  // the last stretch that starts in each page
    uint64_t lastPage = NOWHERE;
    uint32_t* lastOfPage = nullptr;

    // Where the code of each stretch is. Threads look into this list at any time. An entry stays
    // with its key for good, and only its code goes when the stretch is dropped. A list that was
    // replaced has no code left, and hardly any memory. It is kept for those who are still looking.
    Fixed<uint64_t> list;
    Fixed<uint32_t> numbers;  // of the stretches, in the order of the list
    std::vector<Fixed<uint64_t>> oldLists, olderLists;
    size_t taken = 0;
    std::vector<std::unique_ptr<Room>> rooms;
    // Where the last two rooms start, for those who ask without the lock.
    const uint32_t* starts[2] = {};
    uint32_t newest = 0, number = ~0u;  // of the latest room, for its tag
    std::vector<TableEntry*> tables;  // of the threads
    std::vector<uint32_t*> resting;   // what `drop` has just changed
    Counts counts;

    explicit Parts(const Options& given) : options(given), translator(options, shared) { newRoom(); }
    ~Parts() { for (TableEntry* table : tables) system::giveRoom(table, THREAD_SIZE); }

    bool newRoom() {
        auto room = std::make_unique<Room>();
        room->size = options.room;
        room->start = system::takeCodeRoom(options.room);
        if (!room->start) return false;
        Assembler& a = translator;
        a.code = room->start;
        a.limit = room->start + options.room / 4;
        a.full = false;  // it was the old room that had no place left
        // One to twelve bits next to each other above all addresses, so that one instruction can change them.
        do number++; while (number % 16 + number / 16 % 16 >= 12);
        shared.tag = ((2ull << number / 16 % 16) - 1) << (48 + number % 16);
        const auto enter = Translator::writeShared(a, shared, options.wide);
        room->link = shared.link;
        room->linkCall = shared.linkCall;
        clean(room->start, a.code);
        __atomic_store_n(&starts[newest ^= 1], room->start, __ATOMIC_RELEASE);
        // Threads go in through this without the lock, so not a moment earlier.
        __atomic_store_n(&shared.enter, enter, __ATOMIC_RELEASE);
        blocks.clear();
        pages.clear();
        freeBlock = 0;
        lastPage = NOWHERE;
        olderLists = std::move(oldLists);
        oldLists.clear();
        newList(list.get() ? numbers.size() : 1 << 12);
        if (rooms.size() > 1) rooms.erase(rooms.begin());
        if (!rooms.empty()) for (size_t n = 0; n < rooms.back()->jumps.size(); n++) rooms.back()->part(rooms.back()->jumps[n]);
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
            if (const uint32_t* code = translator.translate(key, end, once)) {
                room.made.add({uint32_t(first - room.start), room.marks.end(), addressOf(key)});
                room.marks.add(translator.marks);
                for (const Site& site : translator.sites) {
                    room.jumps.add({uint32_t(site.at - room.start), site.calls ? CALLS : site.branch ? uint32_t(site.branch - room.start) : 0, 0});
                    // Where that goes may be there already.
                    uint64_t to;
                    memcpy(&to, site.at + (site.calls ? Translator::callKey(options.wide) : 1), 8);
                    const size_t at = placeOf(to);
                    if (entries(list.get())[at].code) lead(uint32_t(room.jumps.size() - 1), numbers[at], false);
                }
                clean(first, a.code);
                counts.blocks++;
                counts.words += uint64_t(a.code - first);
                return code;
            }
            a.code = first;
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
        Fixed<uint64_t> next(2 + 2 * (size + NEARBY));
        next[0] = uint64_t(64 - __builtin_ctzll(size));
        for (size_t n = 0; n < size + NEARBY; n++) entries(next.get())[n].pc = NOWHERE;
        const size_t before = numbers.size();
        std::swap(list, next);
        numbers = Fixed<uint32_t>(size);
        taken = 0;
        __atomic_store_n(&shared.list, list.get(), __ATOMIC_RELEASE);
        if (!next.get()) return;
        for (size_t n = 0; n < before; n++) __atomic_store_n(&entries(next.get())[n].code, nullptr, __ATOMIC_RELAXED);
        next.empty();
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
    uint32_t add(uint64_t key, const uint32_t* code) {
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
            blocks.add({});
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
        block = {};
        block.key = key;
        block.next = *lastOfPage;
        *lastOfPage = number;
        enlist(key, code, number);
        return number;
    }

    // The number of a stretch, which is translated if it was not yet. 0 if there is no room.
    uint32_t find(uint64_t key) {
        const size_t at = placeOf(key);
        if (!entries(list.get())[at].code) return make(key, 0);
        const uint32_t number = numbers[at];
        Block& block = blocks[number - 1];
        if (!block.resting) return number;
        uint32_t* const code = codeOf(number);
        const uint32_t* const kept = code - block.ahead;
        if (block.worn || !translator.isSame(addressOf(key), block.length, kept + 1, Care(block.care))) return make(key, number);
        replace(code, *kept);
        block.resting = 0;
        counts.kept++;
        return number;
    }

    // Translates a stretch, in the place of the one of that number if there is any.
    uint32_t make(uint64_t key, uint32_t number) {
        const uint64_t pc = addressOf(key);
        const Room* const before = rooms.back().get();
        uint64_t end = pc + 1;
        const bool foreign = options.leave && options.foreign(options.context, pc);
        const uint32_t* const code = foreign ? wayOut(pc) : translate(key, end, false);
        if (!code) return 0;
        const bool replaces = number && rooms.back().get() == before;
        if (!replaces) number = add(key, code);
        Block& block = blocks[number - 1];
        block.length = uint32_t(end - pc) & 0xFFFF;
        block.ahead = foreign ? 0 : translator.ahead & 0xFF;
        block.care = foreign ? 0 : uint32_t(translator.care) & 3;
        block.resting = block.worn = 0;
        block.code = uint32_t(code - rooms.back()->start);
        if (!replaces) return number;
        // The first word of the old code goes on leading to the runner, for those who still come there.
        __atomic_store_n(&entries(list.get())[placeOf(key)].code, code, __ATOMIC_RELEASE);
        const Room& room = *rooms.back();
        for (uint32_t which = block.from; which;) {
            const Jump& jump = room.jumps[which - 1];
            room.join(jump, code, true);
            which = jump.next == LAST ? 0 : jump.next;
        }
        return number;
    }

    uint32_t* codeOf(uint32_t number) const { return rooms.back()->start + blocks[number - 1].code; }

    // From now on nobody gets into a stretch without another look at the program's code.
    void rest(Block& block) {
        uint32_t* const code = rooms.back()->start + block.code;
        uint32_t* const kept = code - block.ahead;
        *kept = *code;
        block.resting = 1;
        __atomic_store_n(code, Assembler::jumpFrom(code, kept + Translator::WAY_AGAIN), __ATOMIC_RELEASE);
    }

    // A stretch that looks after itself found that it is not what the program's code says any more, or
    // it is time to find out whether that still has to be asked each time.
    void wear(uint64_t key) {
        const size_t at = placeOf(key);
        if (!entries(list.get())[at].code) return;
        Block& block = blocks[numbers[at] - 1];
        if (Care(block.care) != Care::Loose) return;
        if (!block.resting) {
            rest(block);
            clean(codeOf(numbers[at]), codeOf(numbers[at]) + 1);
        }
        block.worn = 1;
    }

    // Has a jump of the present room, by its number there, go straight to a stretch.
    void lead(uint32_t which, uint32_t number, bool runs) {
        Room& room = *rooms.back();
        Jump& jump = room.jumps[which];
        room.join(jump, codeOf(number), runs);
        // Another thread may have come from the same jump just before.
        if (jump.next) return;
        uint32_t& from = blocks[number - 1].from;
        jump.next = from ? from : LAST;
        from = which + 1;
    }

    static TableEntry& entry(void* table, uint64_t key) { return static_cast<TableEntry*>(table)[key & ((1u << TABLE_BITS) - 1)]; }
    // Zeros are nobody's key anywhere but in the first place, where a key of 0 belongs. So a new table
    // is as good as empty, and a thread that runs little code has only a little of it in memory.
    static TableEntry* newTable() {
        auto* const table = static_cast<TableEntry*>(system::takeRoom(THREAD_SIZE));
        table[0].pc = NOWHERE;
        return table;
    }
    static void clear(TableEntry* table) {
        for (size_t n = 0; n < size_t(1) << TABLE_BITS; n++) {
            if (__atomic_load_n(&table[n].pc, __ATOMIC_RELAXED)) __atomic_store_n(&table[n].pc, NOWHERE, __ATOMIC_RELAXED);
        }
    }

    // The program's code from here to there may not be what it was. Stretches that look after
    // themselves notice that without us, unless even that is not possible any more.
    void drop(uint64_t from, uint64_t to, bool all) {
        // No stretch is longer than this.
        constexpr uint64_t LONGEST = Translator::LONGEST * 15;
        resting.clear();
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
                if (Care(block.care) != Care::None) {
                    if (!block.resting && (all || Care(block.care) == Care::Watched)) {
                        rest(block);
                        resting.push_back(codeOf(number));
                    }
                    link = &block.next;
                    continue;
                }
                *link = block.next;
                forget(block.key);
                while (block.from) {
                    Jump& jump = rooms.back()->jumps[block.from - 1];
                    rooms.back()->part(jump);
                    block.from = jump.next == LAST ? 0 : jump.next;
                    jump.next = 0;
                }
                block.next = freeBlock;
                freeBlock = number;
            }
        }
        system::cleanWords(resting.data(), resting.size());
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
    const Holding holding(parts->lock);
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
        state.returns = 0;
    }
    if (!state.returns) state.returns = endOfRing(state.table);
    // How the thread came here: by a jump that can go straight from now on, or by code that may not be
    // what it was, and then what is noted down for this thread leads nowhere else.
    bool link = false, again = false;
    const auto isOurs = [](Stop stop) { return stop == Stop::Link || stop == Stop::Lookup || stop == Stop::Stale || stop == Stop::Again; };
    for (;; stopped = false) {
        if (stopped) {
            if (!isOurs(state.stop)) return state.stop;
            link = state.stop == Stop::Link;
            again = state.stop == Stop::Again || state.stop == Stop::Stale;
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
        } else if (!link && !again && known.pc == key) {
            code = known.code;
        } else if (p.options.foreign && (state.top || !p.options.leave) && p.options.foreign(p.options.context, state.pc)) {
            return state.stop = Stop::Foreign;
        } else if (link || again || !(code = p.note(known, key))) {
            const Holding holding(p.lock);
            if (again && state.stop == Stop::Stale) p.wear(key);
            if (const uint32_t number = p.find(key)) {
                code = p.codeOf(number);
                if (link) {
                    // A direct jump reaches only as far as the same room.
                    const uint32_t* const site = reinterpret_cast<const uint32_t*>(state.link) - 1;
                    const Parts::Room& room = *p.rooms.back();
                    if (room.holds(site)) p.lead(uint32_t(room.jumpAt(site)), number, true);
                }
                known.code = code;
                known.pc = key;
            }
        }
        if (!code) return Stop::Full;
        p.counts.entries++;
        __atomic_load_n(&p.shared.enter, __ATOMIC_ACQUIRE)(&state, code);
        if (!isOurs(state.stop)) return state.stop;
        link = state.stop == Stop::Link;
        again = state.stop == Stop::Again || state.stop == Stop::Stale;
    }
}

bool Machine::holds(const void* at) const {
    for (const auto& place : parts->starts) {
        const uint32_t* const start = __atomic_load_n(&place, __ATOMIC_ACQUIRE);
        if (start && at >= start && at < start + parts->options.room / 4) return true;
    }
    return false;
}

uint64_t Machine::instructionAt(const void* at) {
    const Holding holding(parts->lock);
    uint64_t pc = 0;
    Mark mark;
    if (const Parts::Room* room = parts->roomOf(at)) room->markOf(static_cast<const uint32_t*>(at), mark, pc);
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
    Mark mark;
    if (!room->markOf(at, mark, pc)) return false;
    state.pc = pc;
    state.top = mark.top;
    if (helping) return true;
    for (int r = 0; r < 16; r++) state.gpr[r] = p.options.wide ? from.x[HOST[r]] : uint32_t(from.x[HOST[r]]);
    state.nzcv = mark.added ? from.nzcv ^ 1u << 29 : from.nzcv;
    state.parity = from.x[PARITY];
    state.adjust = from.x[ADJUST];
    state.returns = from.x[RETURNS];
    memcpy(state.vector, from.v, sizeof(state.vector));
    for (int n = 0; n < 8; n++) memcpy(&state.media[n], from.v[MEDIA + n], 8);
    for (int n = 0; n < WAITERS; n++) {
        const uint32_t waiter = mark.waiting >> 6 * n & 63;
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
    Mark mark;
    if ((!isLoad && !isStore) || !room->markOf(word, mark, pc)) return false;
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
    mark.word = 0;
    room->made.add({uint32_t(aside - room->start), room->marks.end(), pc - mark.pc});
    room->marks.add({mark});
    clean(aside, a.code);
    aim(word, aside);
    return true;
}

void Machine::forgetThread(State& state) {
    const Holding holding(parts->lock);
    auto& tables = parts->tables;
    for (size_t n = 0; n < tables.size(); n++) {
        if (tables[n] != state.table) continue;
        system::giveRoom(tables[n], THREAD_SIZE);
        tables.erase(tables.begin() + ptrdiff_t(n));
        break;
    }
    state.table = nullptr;
    state.returns = 0;
}

void Machine::forget(uint64_t from, uint64_t size) {
    Parts& p = *parts;
    const Holding holding(p.lock);
    p.translator.forget();
    p.drop(from, from + size, false);
}

void Machine::forget(uint64_t from, uint64_t size, const std::function<void()>& then) {
    Parts& p = *parts;
    const Holding holding(p.lock);
    p.translator.forget();
    p.drop(from, from + size, true);
    then();
}

}  // namespace cpu
