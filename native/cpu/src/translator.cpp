#include "translator.h"
#include "uneven.h"

#include <cstring>

#include "registers.h"

namespace cpu {

// ---- The program's code ----

const uint8_t* Translator::read(uint64_t pc, size_t& size, bool guess) const {
    Piece& p = guess ? guessed : piece;
    const bool complete = p.size == p.asked;
    if (pc < p.from || pc - p.from >= p.size || (complete && pc - p.from + 15 > p.size)) {
        // The next page is touched only where an instruction may reach into it.
        const size_t rest = 0x1000 - (pc & 0xFFF);
        p.from = pc;
        p.asked = rest < 15 ? 15 : rest < sizeof(p.bytes) ? rest : sizeof(p.bytes);
        p.size = options.read(options.context, pc, p.bytes, p.asked, guess);
    }
    const size_t at = size_t(pc - p.from);
    size = p.size - at < 15 ? p.size - at : 15;
    return p.bytes + at;
}

Care Translator::careOf(uint64_t pc, size_t length) const {
    if (!options.care) return Care::None;
    Care most = options.care(options.context, pc + length - 1);
    for (uint64_t at = pc; at < pc + length; at = (at | 0xFFF) + 1) {
        const Care here = options.care(options.context, at);
        if (here > most) most = here;
    }
    return most;
}

// Each step can be undone, so code that differs in one place only always has another sum.
uint64_t Translator::sumOf(const uint8_t* bytes, size_t size) {
    uint64_t sum = size;
    for (size_t n = 0; n < size; n += 8) {
        uint64_t part = 0;
        memcpy(&part, bytes + n, size - n < 8 ? size - n : 8);
        sum = (sum ^ part) * HASH;
        sum ^= sum >> 32;
    }
    return sum;
}

bool Translator::isSame(const Run& run) const {
    // Once all of it is watched no change to it goes unnoticed.
    if (careOf(run.pc, run.length) != run.care) return false;
    std::vector<uint8_t> now(run.length);
    return options.read(options.context, run.pc, now.data(), run.length, false) == run.length && sumOf(now.data(), run.length) == run.sum;
}

// Nobody comes this way until the first word of the code leads here.
void Translator::wayAgain() {
    put(0);
    put(uint32_t(runs.front().sum));
    put(uint32_t(runs.front().sum >> 32));
    movImm(PLACE, start);
    storeTop();
    jump(shared.again);
}

// Compares the program's code with a copy that lies behind the translated one, and leaves if it is not
// the same any more. The same now and then without that, for by now the program may be done with it.
void Translator::lookAtItself() {
    constexpr uint32_t TIMES = 4096;
    constexpr int DIFFERENCE = WAITING, COPY = 16;
    const uint32_t sourceSize = runs.front().length;
    Label& stale = atEnd([this] { leave(Stop::Stale, start); });
    Label* const copy = wayBack();
    adr(BRIEF, *copy);
    ldr(2, T0, BRIEF);
    addSubImm(false, true, false, T0, T0, 1);
    str(2, T0, BRIEF);
    cbz(false, T0, stale);
    movImm(PLACE, start);
    bool first = true;
    const auto differ = [&](int a, int b) {
        v3(EOR, first ? DIFFERENCE : a, a, b);
        if (!first) v3(ORR, DIFFERENCE, DIFFERENCE, a);
        first = false;
    };
    const auto compare = [&](int log, int at) {
        ldrV(log, V0, PLACE, at);
        ldrV(log, V1, BRIEF, COPY + at);
        differ(V0, V1);
    };
    const int size = int(sourceSize);
    if (size >= 16) {
        int n = 0;
        for (; size - n >= 32; n += 32) {
            ldpQ(V0, V1, PLACE, n);
            ldpQ(V2, V3, BRIEF, COPY + n);
            differ(V0, V2);
            differ(V1, V3);
        }
        if (size - n >= 16) {
            compare(4, n);
            n += 16;
        }
        if (n < size) {
            // The last 16 bytes, some of them for the second time.
            addSubImm(true, false, false, PLACE, PLACE, uint32_t(size - 16));
            addSubImm(true, false, false, BRIEF, BRIEF, uint32_t(size - 16));
            compare(4, 0);
        }
        largestOfPairs(DIFFERENCE, DIFFERENCE);
    } else if (size >= 4) {
        const int log = size >= 8 ? 3 : 2;
        compare(log, 0);
        if (size > 1 << log) compare(log, size - (1 << log));
    } else {
        for (int n = 0; n < size; n++) compare(0, n);
    }
    fromVector64(T0, DIFFERENCE);
    cbnz(true, T0, stale);
    atEnd([this, copy, sourceSize] {
        bind(*copy);
        put(TIMES);
        for (int n = 0; n < 3; n++) put(0);
        for (size_t n = 0; n < sourceSize; n += 4) {
            uint32_t word = 0;
            memcpy(&word, source.data() + n, sourceSize - n < 4 ? sourceSize - n : 4);
            put(word);
        }
    });
}

// ---- Flags ----

// What the code at `pc` still wants to know of the flags, and in the upper byte those of which it was
// not found out. It is only looked at, never run.
uint16_t Translator::wantedAt(uint64_t pc) const {
    struct { uint64_t pc; uint8_t settled; } left[4] = {{pc, 0}};
    constexpr int WAYS = 4, STEPS = 24;
    uint8_t wanted = 0, unknown = 0;
    for (int count = 1, step = 0; count;) {
        auto [at, settled] = left[--count];
        while (settled != ALL_FLAGS) {
            if (step++ >= STEPS) {
                unknown |= ALL_FLAGS & ~settled;
                break;
            }
            size_t size;
            const uint8_t* const bytes = read(at, size, true);
            const Instruction i = decode(bytes, size, at, options.wide);
            const uint8_t open = ALL_FLAGS & ~settled;
            // Where the program stops, whoever looks at it sees all of them.
            if (i.op == Op::Breakpoint || i.op == Op::Interrupt || i.op == Op::Syscall || i.op == Op::Trap || i.op == Op::Unknown) {
                wanted |= open;
                break;
            }
            wanted |= i.reads & open;
            if (!i.maybe) settled |= i.writes | i.vague;
            at = i.next();
            if (i.op == Op::Jump || i.op == Op::Call) {
                at = i.target;
            } else if (i.op == Op::JumpIf || i.op == Op::Loop || i.op == Op::JumpIfZeroCount) {
                if (count < WAYS) left[count++] = {i.target, settled};
                else unknown |= ALL_FLAGS & ~settled;
            } else if (i.endsBlock()) {
                unknown |= ALL_FLAGS & ~settled;
                break;
            }
        }
    }
    return uint16_t(wanted | unknown << 8);
}

void Translator::carryAsAfter(Carry form) {
    if (carry == form) return;
    readFlags(FLAGS);
    logicImm(false, 2, FLAGS, FLAGS, 1u << 29);
    writeFlags(FLAGS);
    carry = form;
}

// All but the parity, which the processor does not have.
Cond Translator::condition(int x86) {
    Cond result = AL;
    switch (x86 >> 1) {
        case 0: result = VS; break;
        case 1: result = carry == Carry::Subtracted ? LO : HS; break;
        case 2: result = EQ; break;
        case 3: carryAsAfter(Carry::Subtracted); result = LS; break;
        case 4: result = MI; break;
        case 6: result = LT; break;
        case 7: result = LE; break;
    }
    return x86 & 1 ? opposite(result) : result;
}

// The lowest bit becomes 1 where the parity flag is 0.
void Translator::oddParity(Reg to) {
    eor(false, to, PARITY, PARITY, LSR, 4);
    eor(false, to, to, to, LSR, 2);
    eor(false, to, to, to, LSR, 1);
}

// Flags of a result that no arithmetic set, with the carry and overflow given as 0 or 1.
void Translator::flagsOf(Reg result, int size, Reg carryBit, Reg overflowBit) {
    if (wants(PF)) mov(true, PARITY, result);
    if (!wants(CF | ZF | SF | OF)) return;
    const bool setCarry = wants(CF) && carryBit != ZR, setOverflow = wants(OF) && overflowBit != ZR;
    if (size < 4 && !wants(CF | SF) && !setOverflow) {
        logicImm(false, 3, ZR, result, size == 1 ? 0xFF : 0xFFFF);
        carry = Carry::Added;
        return;
    }
    carry = Carry::Subtracted;
    if (setCarry && !setOverflow && !wants(ZF | SF)) {
        cmp(false, ZR, carryBit);
        return;
    }
    if (size >= 4) {
        cmp(size == 8, result, ZR);
    } else {
        lsl(false, BRIEF, result, 32 - 8 * size);
        cmp(false, BRIEF, ZR);
    }
    if (!setCarry && !setOverflow) return;
    readFlags(FLAGS);
    if (setCarry) {
        logicImm(false, 2, BRIEF, carryBit, 1);
        bfi(false, FLAGS, BRIEF, 29, 1);
    }
    if (setOverflow) bfi(false, FLAGS, overflowBit, 28, 1);
    writeFlags(FLAGS);
}

// Changes the carry, and the overflow if it is given, and leaves the other flags alone.
void Translator::changeFlags(Reg carryBit, Reg overflowBit) {
    const bool setCarry = wants(CF), setOverflow = overflowBit >= 0 && wants(OF);
    if (!setCarry && !setOverflow) return;
    if (setCarry && !wants(ZF | SF | OF)) {
        cmp(false, ZR, carryBit);
        carry = Carry::Subtracted;
        return;
    }
    readFlags(FLAGS);
    if (setCarry) {
        logicImm(false, 2, BRIEF, carryBit, 1);
        bfi(false, FLAGS, BRIEF, 29, 1);
        carry = Carry::Subtracted;
    }
    if (setOverflow) bfi(false, FLAGS, overflowBit, 28, 1);
    writeFlags(FLAGS);
}

void Translator::changeZero(Reg zeroBit) {
    if (!wants(ZF)) return;
    readFlags(FLAGS);
    bfi(false, FLAGS, zeroBit, 30, 1);
    writeFlags(FLAGS);
}

// ---- Going on ----

Translator::Flow Translator::flowNow() const {
    Flow now;
    now.top = top;
    now.cleared = cleared;
    now.stack = onStack & bases;
    for (int r = 0; r < 16; r++) {
        now.waiting[r] = int8_t(waiting[r]);
        now.size[r] = uint8_t(waiting[r] < 0 ? 0 : waitingSize[r]);
        now.used[r] = used[r];
    }
    return now;
}

Translator::Flow Translator::flowAt(int index) {
    Flow now = flowNow();
    now.stack |= frameAt(index);
    return now;
}

void Translator::flowAs(const Flow& flow) {
    top = flow.top;
    cleared = flow.cleared;
    onStack = flow.stack;
    stored87.next = 0;
    wholes = 0;
    wides = 0;
    asLoaded = 0;
    loose = true;
    nextWaiter = 0;
    for (int r = 0; r < 16; r++) {
        waiting[r] = flow.waiting[r];
        used[r] = flow.used[r];
        if (flow.waiting[r] >= 0) waitingSize[r] = flow.size[r];
    }
}

// Whether everything that some place relies on is so.
bool Translator::fits(const Flow& here, const Flow& there) {
    if (there.top != here.top || there.cleared & ~here.cleared || there.stack & ~here.stack) return false;
    for (int r = 0; r < 16; r++) if (here.used[r] > there.used[r]) return false;
    return true;
}

// Whether something that is known here and matters would be forgotten there: that a register points to the
// stack, or that single numbers have nothing beside them that would have to stay.
bool Translator::loses(const Flow& here, const Flow& there) const {
    if (here.stack & ~there.stack) return true;
    for (int r = 0; r < 16; r++) if (singly >> r & 1 && here.used[r] <= 8 && there.used[r] > 8) return true;
    return false;
}

// How much is forgotten in a place that fits.
int Translator::loss(const Flow& here, const Flow& there) const {
    int all = 16 * __builtin_popcount(here.stack & ~there.stack);
    for (int r = 0; r < 16; r++) all += there.used[r] - here.used[r];
    return all;
}

// A place that is not written yet can still do with less, and whoever goes there already has that as well.
Translator::Entry& Translator::widen(Entry& e, const Flow& now) {
    for (int r = 0; r < 16; r++) if (e.flow.used[r] < now.used[r]) e.flow.used[r] = now.used[r];
    e.flow.cleared &= now.cleared;
    e.flow.stack &= now.stack;
    return e;
}

// Where an instruction can be entered with just what is known now. If there is no such place yet, one
// is added where that is worth it.
Translator::Entry* Translator::entryFor(int index) {
    constexpr size_t MANY = 400;
    constexpr int VERSIONS = 5;
    const Flow now = flowAt(index);
    Entry *best = nullptr, *open = nullptr;
    int others = 0;
    bool loops = false;
    for (size_t n = 0; n < entries.size(); n++) {
        Entry& e = entries[n];
        if (int(e.index) != index || e.flow.top != now.top) continue;
        others++;
        loops |= e.written;
        if (memcmp(e.flow.waiting, now.waiting, sizeof(now.waiting)) || memcmp(e.flow.size, now.size, sizeof(now.size))) continue;
        if (!fits(now, e.flow)) open = e.written ? open : &e;
        else if (!best || loss(now, e.flow) < loss(now, best->flow)) best = &e;
    }
    if (best && !loses(now, best->flow)) return best;
    if (open && !loses(open->flow, now)) return &widen(*open, now);
    // A loop is written once more if it leaves other things behind than it started with, for it mostly
    // does so each time. The first time round little is known, above all where it was entered in the middle.
    const size_t written = size_t((cold ? otherCode : this->Assembler::code) - begin[0]);
    const bool isShort = written < 200 + 8 * code.size() && entries.size() <= MANY;
    const bool may = kind == Kind::Whole && (!others || (loops && others < VERSIONS && isShort));
    if (!may) return best ? best : open ? &widen(*open, now) : nullptr;
    Entry& e = entries.add();
    e = {uint32_t(index), now, {}, nullptr, false};
    return &e;
}

// Brings everything into the state that some place asks for, if it fits.
void Translator::conform(const Flow& flow) {
    for (int r = 0; r < 16; r++) if (waiting[r] >= 0 && (waiting[r] != flow.waiting[r] || waitingSize[r] != flow.size[r])) settle(r);
    for (int r = 0; r < 16; r++) {
        if (flow.waiting[r] < 0 || waiting[r] >= 0) continue;
        vmov(flow.waiting[r], r);
        waiting[r] = flow.waiting[r];
        waitingSize[r] = flow.size[r];
    }
    cleared = flow.cleared;
    onStack = flow.stack;
    memcpy(used, flow.used, sizeof(flow.used));
}

// The place where an instruction is entered from here, once all is as that place asks for.
Translator::Entry& Translator::arrive(int index) {
    if (Entry* const e = entryFor(index)) return *e;
    const Flow now = flowAt(index);
    Entry *best = nullptr, *open = nullptr;
    for (size_t n = 0; n < entries.size(); n++) {
        Entry& e = entries[n];
        if (int(e.index) != index || e.flow.top != top) continue;
        if (!fits(now, e.flow)) open = e.written ? open : &e;
        else if (!best || loss(now, e.flow) < loss(now, best->flow)) best = &e;
    }
    if (open && (!best || loses(now, best->flow))) best = &widen(*open, now);
    if (best) {
        conform(best->flow);
        return *best;
    }
    // One that relies on nothing, so that there never have to be many.
    cleared = 0;
    useAll();
    onStack = THE_STACK;
    Entry& e = entries.add();
    e = {uint32_t(index), flowAt(index), {}, nullptr, false};
    return e;
}

bool Translator::wantsCarryAt(uint64_t pc) const {
    const int index = kind == Kind::Whole ? indexOf(pc) : -1;
    if (index >= 0) return needs[size_t(index)].sure & CF;
    return wantedAt(pc) & (CF | CF << 8);
}

// A label that leads to that place in the program, for a branch on a condition.
Label& Translator::wayTo(uint64_t to) {
    const int index = indexOf(to);
    if (index >= 0 && (carry == Carry::Subtracted || !wantsCarryAt(to))) {
        if (Entry* const e = entryFor(index)) return e->label;
    }
    return atEnd([this, to] { go(to); });
}

void Translator::go(uint64_t to) {
    if (carry != Carry::Subtracted && wantsCarryAt(to)) carryAsAfter(Carry::Subtracted);
    const int index = indexOf(to);
    if (index >= 0 && (kind == Kind::Whole || top == startTop)) return b(arrive(index).label);
    settleAll();
    const auto site = [this, to, returns = to < current] {
        const uint64_t key = keyOf(to, uint32_t(top));
        sites.push_back({this->Assembler::code, nullptr, returns});
        call(shared.link);
        put(uint32_t(key));
        put(uint32_t(key >> 32));
    };
    if (cold) site();
    else b(atEnd(site));
}

// Makes a key of the address in PLACE.
void Translator::addTop() {
    if (!top || logicImm(true, 1, PLACE, PLACE, uint64_t(top) << TOP_AT)) return;
    // 5 is the only one with a gap.
    for (const int bit : {0, 2}) logicImm(true, 1, PLACE, PLACE, 1ull << (TOP_AT + bit));
}

// The return address of a call is in T0.
void Translator::noteCall(uint64_t next, Label& back) {
    const uint64_t tag = shared.tag ^ (options.wide ? uint64_t(top) << TOP_AT : 0);
    if (!logicImm(true, 2, T1, T0, tag)) movImm(T1, next ^ tag);
    adr(T2, back);
    stpPre(T1, T2, RETURNS, -16);
    // One before the start of the ring is its end.
    logicImm(true, 1, RETURNS, RETURNS, RING);
}

// Comes right after a call, where the return of what was called leads.
void Translator::comeBack(uint64_t to) {
    carry = Carry::Subtracted;
    onStack &= ~CALLED;
    mark(to);
    if (!options.wide) {
        // T3 tells the top of the x87 stack. Functions leave there what they give back, if it is a fraction.
        addSubImm(false, true, false, T0, T3, uint32_t(top));
        cbnz(false, T0, atEnd([this, to] {
            Label other;
            cleared = 0;
            useAll();
            top = (top - 1) & 7;
            addSubImm(false, true, false, T0, T3, uint32_t(top));
            cbnz(false, T0, other);
            go(to);
            bind(other);
            str(2, T3, STATE, FIELD(top));
            movImm(PLACE, to);
            jump(shared.lookup);
        }));
    }
    // Whoever was called may have changed these.
    cleared = 0;
    useAll();
    wholes = 0;
    wides = 0;
    asLoaded = 0;
    loose = true;
    if (!goesOn) go(to);
}

void Translator::callTo(uint64_t to, uint64_t after) {
    // This is how old code finds out where it is. It never comes back.
    if (to == after) return goesOn ? void() : go(to);
    if (carry != Carry::Subtracted && wantedAt(to) & (CF | CF << 8)) carryAsAfter(Carry::Subtracted);
    Label back;
    noteCall(after, back);
    bl(atEnd([this, to] {
        const uint64_t key = keyOf(to, uint32_t(top));
        sites.push_back({this->Assembler::code, nullptr, true});
        call(shared.link);
        put(uint32_t(key));
        put(uint32_t(key >> 32));
    }));
    bind(back);
    comeBack(after);
}

// Returns to PLACE.
void Translator::goBack() {
    if (flagsLeave) carryAsAfter(Carry::Subtracted);
    if (options.wide) addTop();
    else movImm(T3, uint64_t(top));
    ldpPost(T0, LINK, RETURNS, 16);
    eor(true, T0, T0, PLACE);
    logicImm(true, 2, T0, T0, shared.tag);
    cbnz(true, T0, atEnd([this] { jump(shared.missed); }));
    ret();
}

void Translator::goTo(Reg target, bool calls) {
    if (flagsLeave) carryAsAfter(Carry::Subtracted);
    if (target != PLACE) mov(true, PLACE, target);
    addTop();
    Label& miss = atEnd([this] {
        if (top) ubfx(true, PLACE, PLACE, 0, TOP_AT);
        storeTop();
        jump(shared.lookup);
    });
    ldr(3, BRIEF, STATE, FIELD(table));
    eor(true, T0, PLACE, PLACE, LSR, TABLE_FOLD);
    ubfx(true, T0, T0, 0, TABLE_BITS);
    add(true, BRIEF, BRIEF, T0, LSL, 4);
    ldp(T0, T1, BRIEF, 0);
    sub(true, T0, T0, PLACE);
    cbnz(true, T0, miss);
    if (calls) blr(T1);
    else br(T1);
}

void Translator::leave(Stop reason, uint64_t pc) {
    carryAsAfter(Carry::Subtracted);
    storeTop();
    movImm(PLACE, pc);
    movImm(BRIEF, uint32_t(reason));
    jump(shared.stop);
}

// Code that is seldom needed goes to the cold side. It starts with all as it is now.
Label& Translator::atEnd(const Action& write) {
    Late& l = late.add();
    l.carry = carry;
    l.pc = current;
    l.flow = flowNow();
    l.write = write;
    return l.from;
}

// A branch on a bit does not reach the cold side.
void Translator::ifBit(bool isSet, Reg reg, int bit, Label& to) {
    Label skip;
    if (isSet) tbz(reg, bit, skip);
    else tbnz(reg, bit, skip);
    b(to);
    bind(skip);
}

void Translator::help(void (*function)(State*, uint32_t), uint32_t argument) {
    carryAsAfter(Carry::Subtracted);
    movImm(T6, argument);
    movImm(T5, uint64_t(function));
    call(shared.help);
}

// ---- Operands ----

void Translator::constantAdd(bool x, bool sub, bool flags, Reg d, Reg n, int64_t value, Reg spare) {
    const bool turned = value < 0;
    const uint64_t distance = turned ? 0 - uint64_t(value) : uint64_t(value);
    if (distance < 4096) {
        addSubImm(x, sub != turned, flags, d, n, uint32_t(distance));
    } else if (!(distance & 0xFFF) && distance >> 12 < 4096) {
        addSubImm(x, sub != turned, flags, d, n, uint32_t(distance >> 12), true);
    } else {
        movImm(spare, x ? uint64_t(value) : uint32_t(value));
        addSub(x, sub, flags, d, n, spare);
    }
}

Translator::Place Translator::place(const Instruction& i, int size) {
    const Address& a = i.address;
    const bool x = a.wide;
    if (a.relative) {
        const uint64_t to = x ? i.next() + a.offset : uint32_t(i.next() + a.offset);
        const int32_t rest = to & 0xFFF;
        if (rest && !needsWhole(i) && offsetFits(rest, logOf(size)) && adrp(PLACE, to)) return {PLACE, rest};
        movImm(PLACE, to);
        return {PLACE, 0};
    }
    if (a.small) {
        movImm(PLACE, uint32_t(a.offset));
        if (a.base >= 0) add(false, PLACE, PLACE, HOST[a.base]);
        if (a.index >= 0) add(false, PLACE, PLACE, HOST[a.index]);
        ubfx(false, PLACE, PLACE, 0, 16);
        if (a.segment >= 0) {
            ldr(3, BRIEF, STATE, FIELD(segment) + 8 * (a.segment - 4));
            add(false, PLACE, PLACE, BRIEF);
        }
        return {PLACE, 0};
    }
    Reg at = -1;
    if (a.base >= 0 && a.index >= 0) {
        add(x, PLACE, HOST[a.base], HOST[a.index], LSL, a.scale);
        at = PLACE;
    } else if (a.base >= 0) {
        at = HOST[a.base];
        // The upper half of a register does not count in an address of 32 bits.
        if (options.wide && !x) {
            mov(false, PLACE, at);
            at = PLACE;
        }
    } else if (a.index >= 0) {
        lsl(x, PLACE, HOST[a.index], a.scale);
        at = PLACE;
    }
    int32_t offset = int32_t(a.offset);
    if (at < 0) {
        movImm(PLACE, x ? uint64_t(a.offset) : uint32_t(a.offset));
        at = PLACE;
        offset = 0;
    }
    if (a.segment >= 0) {
        ldr(3, BRIEF, STATE, FIELD(segment) + 8 * (a.segment - 4));
        add(options.wide, PLACE, at, BRIEF);
        at = PLACE;
    }
    // A small distance is left to the load or store. It cannot turn around the end of memory in
    // a way that a working program would see: nothing is ever there.
    if (offset && !(needsWhole(i) ? options.extras.offsets && options.loads != Loads::Acquire && isNear(offset) : offsetFits(offset, logOf(size)))) {
        constantAdd(x, false, false, PLACE, at, offset, BRIEF);
        return {PLACE, 0};
    }
    return {at, offset};
}

Reg Translator::wholePlace(const Instruction& i) { return wholePlace(place(i, 1)); }

Reg Translator::wholePlace(const Place& at) {
    if (!at.offset) return at.base;
    constantAdd(true, false, false, PLACE, at.base, at.offset, BRIEF);
    return PLACE;
}

bool Translator::ordered(const Instruction& i) const { return options.strict && !i.free && !isOnStack(i) && i.op != Op::Vector && i.op != Op::Float && i.op != Op::Wide; }

// The ordered kinds of load and store take no distance, and stop at some addresses that are not a
// multiple of the size. Machine::unaligned then replaces the one that did.

bool Translator::needsWhole(const Instruction& i) const {
    return ordered(i) && (options.loads != Loads::Fenced || (i.to.kind == Operand::Memory && options.stores == Stores::Release));
}

void Translator::load(int size, Reg to, Place from, bool ordered) {
    const int log = logOf(size);
    if (ordered && options.loads == Loads::Acquire) return ldar(log, to, wholePlace(from));
    if (ordered && options.loads == Loads::Newer) {
        if (options.extras.offsets && isNear(from.offset)) return ldapur(log, to, from.base, from.offset);
        return ldapr(log, to, wholePlace(from));
    }
    ldr(log, to, from.base, from.offset);
    if (ordered) barrierAfterLoad();
}

// Loads that are ordered hold back the stores after them by themselves, but those of vectors are not.
void Translator::store(int size, Reg from, Place to, bool ordered) {
    if (ordered && options.stores == Stores::Release) {
        if (options.extras.offsets && to.offset && isNear(to.offset)) stlur(logOf(size), from, to.base, to.offset);
        else stlr(logOf(size), from, wholePlace(to));
    } else {
        if (ordered && loose) barrier();
        else if (ordered && options.stores == Stores::Barred) barrier();
        else if (ordered) barrierBeforeStore();
        if (ordered) loose = false;
        str(logOf(size), from, to.base, to.offset);
    }
    if (!isLoose()) return;
    str(3, wholePlace(to), STATE, FIELD(written));
    wrote = true;
}

// Bits above the size asked for may be anything, except for what comes from memory.
Reg Translator::get(const Instruction& i, const Operand& o, int size, Reg spare, Place& at) {
    switch (o.kind) {
        case Operand::Register: return HOST[o.reg];
        case Operand::High: ubfx(false, spare, HOST[o.reg], 8, 8); return spare;
        case Operand::Memory:
            at = place(i, size);
            load(size, spare, at, ordered(i));
            return spare;
        default: movImm(spare, size == 8 ? uint64_t(i.immediate) : uint32_t(i.immediate)); return spare;
    }
}

Reg Translator::extended(Reg from, int size, bool isSigned, Reg to) {
    if (size == 8) return from;
    if (isSigned) sbfx(true, to, from, 0, 8 * size);
    else ubfx(true, to, from, 0, 8 * size);
    return to;
}

void Translator::set(const Instruction& i, const Operand& o, int size, Reg value, const Place& at) {
    if (o.kind == Operand::Memory) store(size, value, at, ordered(i));
    else if (o.kind == Operand::High) bfi(options.wide, HOST[o.reg], value, 8, 8);
    else if (size < 4) bfi(options.wide, HOST[o.reg], value, 0, 8 * size);
    else if (value != HOST[o.reg]) mov(size == 8, HOST[o.reg], value);
}

Translator::Second Translator::second(const Instruction& i, int size, Reg spare, Place& at) {
    if (i.from.kind == Operand::Immediate) return {true, i.immediate, ZR};
    return {false, 0, get(i, i.from, size, spare, at)};
}

Reg Translator::inRegister(const Second& s, int size, Reg spare) {
    if (!s.constant) return s.reg;
    movImm(spare, size == 8 ? uint64_t(s.value) : uint32_t(s.value));
    return spare;
}

// ---- Arithmetic ----

// Works out one of the eight basic operations with the flags that are wanted. Without `needed`
// the result itself does not matter, and `result` is only a place to use.
void Translator::compute(AluOp op, int size, Reg a, Second b, Reg result, bool needed, bool isAlone) {
    const uint32_t part = size == 1 ? 0xFF : 0xFFFF;
    const bool x = size == 8, flags = wants(CF | ZF | SF | OF);
    const bool sub = op == AluOp::Sub || op == AluOp::Cmp || op == AluOp::Sbb;
    const bool withCarry = op == AluOp::Adc || op == AluOp::Sbb;
    if (!needed && !wants(PF | AF)) result = ZR;

    if (sub || withCarry || op == AluOp::Add) {
        if (wants(AF)) {
            if (!b.constant) eor(true, ADJUST, a, b.reg);
            else if (b.value & 16) logicImm(true, 2, ADJUST, a, 16);
            else mov(true, ADJUST, a);
        }
        const Carry form = sub ? Carry::Subtracted : Carry::Added;
        if (withCarry && size < 4) {
            withCarryNarrow(sub, size, a, b, result);
        } else if (withCarry) {
            const Reg other = inRegister(b, size, BRIEF);
            carryAsAfter(form);
            adcSbc(x, sub, flags, result, a, other);
        } else if (size < 4 && flags && sub && result == ZR && !wants(SF | OF) && (isAlone || b.constant)) {
            // Which one is larger shows in whole registers as well, once there is nothing else in them.
            const uint32_t value = uint32_t(b.value) & part;
            if (b.constant && !value && !isAlone && !wants(CF)) {
                logicImm(false, 3, ZR, a, part);
                carry = Carry::Added;
            } else {
                if (!isAlone) ubfx(false, BRIEF, a, 0, 8 * size);
                const Reg first = isAlone ? a : BRIEF;
                if (b.constant) constantAdd(false, true, true, ZR, first, value, FLAGS);
                else cmpPart(first, b.reg, logOf(size));
                carry = form;
            }
        } else if (size < 4 && flags) {
            // At the top of a register the processor's flags are right for small numbers too.
            const int up = 32 - 8 * size;
            lsl(false, BRIEF, a, up);
            if (b.constant) constantAdd(false, sub, true, BRIEF, BRIEF, int32_t(uint32_t(b.value) << up), FLAGS);
            else addSub(false, sub, true, BRIEF, BRIEF, b.reg, LSL, up);
            if (result != ZR) lsr(false, result, BRIEF, up);
            carry = form;
        } else if (flags || result != ZR) {
            if (b.constant) constantAdd(x, sub, flags, result, a, b.value, BRIEF);
            else addSub(x, sub, flags, result, a, b.reg);
            if (flags) carry = form;
        }
        if (wants(AF)) eor(true, ADJUST, ADJUST, result);
        if (wants(PF)) mov(true, PARITY, result);
        return;
    }

    if (!b.constant && b.reg == a) {
        const Reg same = op == AluOp::Xor ? ZR : a;
        // Even onto itself this clears the upper half.
        if (needed && (result != same || (size == 4 && options.wide))) mov(size != 4, result, same);
        flagsOf(same, size);
        return;
    }
    const uint32_t bits = uint32_t(b.value) & part;
    if (op == AluOp::And && size < 4 && b.constant && bits && flags && result == ZR && (bits <= part >> 1 || !wants(SF))) {
        // What is left is never below zero, or nobody asks.
        if (!wants(CF) && logicImm(false, 3, ZR, a, bits)) {
            carry = Carry::Added;
            return;
        }
        if (bits <= part >> 1 && logicImm(false, 0, BRIEF, a, bits)) {
            cmp(false, BRIEF, ZR);
            carry = Carry::Subtracted;
            return;
        }
    }
    const uint64_t value = x ? uint64_t(b.value) : uint32_t(b.value);
    const bool direct = op == AluOp::And && size >= 4 && flags && !wants(CF);
    const int kind = direct ? 3 : op == AluOp::And ? 0 : op == AluOp::Or ? 1 : 2;
    const Reg to = result != ZR || direct ? result : BRIEF;
    if (!needed && !flags && !wants(PF)) return;
    if (!b.constant) {
        logic(x, kind, to, a, b.reg);
    } else if (!logicImm(x, kind, to, a, value)) {
        movImm(BRIEF, value);
        logic(x, kind, to, a, BRIEF);
    }
    if (direct) {
        carry = Carry::Added;
        if (wants(PF)) mov(true, PARITY, to);
    } else {
        flagsOf(to, size);
    }
}

// The processor adds a carry only at the bottom of a register, so for small numbers this is done by hand.
void Translator::withCarryNarrow(bool sub, int size, Reg a, Second b, Reg result) {
    const int bits = 8 * size;
    cset(T4, carry == Carry::Subtracted ? LO : HS);
    ubfx(false, T6, a, 0, bits);
    if (b.constant) movImm(FLAGS, uint32_t(b.value) & ((1u << bits) - 1));
    else ubfx(false, FLAGS, b.reg, 0, bits);
    addSub(false, sub, false, T3, T6, FLAGS);
    addSub(false, sub, false, T3, T3, T4);
    if (wants(CF | ZF | SF | OF)) {
        ubfx(false, T5, T3, bits, 1);
        eor(false, T4, T6, T3);
        eor(false, T6, sub ? T6 : T3, FLAGS);
        and_(false, T6, T6, T4);
        ubfx(false, T6, T6, bits - 1, 1);
        flagsOf(T3, size, T5, T6);
    }
    if (result != ZR) mov(false, result, T3);
}

// The processor changes memory in one go only where the address is a multiple of the size. x86 does
// so anywhere, so for other addresses there is a longer way. Where one instruction does it all, that
// also keeps the order.
template <typename F> void Translator::evenOrNot(int size, Reg at, const F& write, bool atOnce) {
    if (size > 1) {
        Label* const done = wayBack();
        logicImm(true, 0, T3, at, uint64_t(size - 1));
        cbnz(false, T3, atEnd([this, done, write, atOnce] {
            barrier();
            write(false);
            if (atOnce) barrier();
            b(*done);
        }));
        write(true);
        bind(*done);
    } else {
        write(true);
    }
    if (!atOnce) barrier();
}

// Where something is stored in any case, that alone holds back what came before.
void Translator::loadLocked(bool even, int size, Reg at, bool stores) {
    if (even && stores) ldxr(logOf(size), T0, at);
    else if (even) ldaxr(logOf(size), T0, at);
    else ldr(logOf(size), T0, at);
}

void Translator::storeLocked(bool even, int size, Reg value, Reg at, Label& again) {
    if (even) stlxr(logOf(size), T3, value, at);
    else swapUneven(size, value, at);
    cbnz(false, T3, again);
}

// Puts `value` at an odd address if T0 is still there. T3 is not zero if it is not. The same as the
// function of this name in uneven.cpp. The flags stay as they are.
void Translator::swapUneven(int size, Reg value, Reg at) {
    constexpr Reg SP = 31;
    constexpr int ROOM = 64, COPY = 48;
    const int log = logOf(size);
    Reg free[6];
    int count = 0;
    for (const Reg r : {T1, T2, T4, T5, T6, BRIEF, FLAGS, PLACE}) if (count < 6 && r != value && r != at) free[count++] = r;
    const Reg start = free[0], offset = free[1], low = free[2], high = free[3], a = free[4], b2 = free[5];
    Label across, end, spin, release;
    addSubImm(true, true, false, SP, SP, ROOM);
    for (int n = 0; n < 6; n += 2) stp(free[n], free[n + 1], SP, 8 * n);
    ubfx(true, offset, at, 0, 4);
    sub(true, start, at, offset);
    movImm(T3, uint64_t(16 - size));
    sub(true, T3, T3, offset);
    tbnz(T3, 63, across);

    // The 16 bytes around it are changed at once. A copy of them has the new value put in.
    ldp(low, high, start, 0);
    stp(low, high, SP, COPY);
    addSubImm(true, false, false, T3, SP, COPY);
    add(true, offset, offset, T3);
    ldr(log, T3, offset);
    eor(true, T3, T3, T0);
    cbnz(true, T3, end);
    str(log, value, offset);
    ldp(a, b2, SP, COPY);
    ldaxp(offset, T3, start);
    eor(true, offset, offset, low);
    eor(true, T3, T3, high);
    orr(true, T3, T3, offset);
    cbnz(true, T3, end);
    stlxp(T3, a, b2, start);
    b(end);

    // Across two of them only a lock helps. Memory that cannot be written has to say so before.
    bind(across);
    for (const int last : {0, size - 1}) {
        Label again;
        addSubImm(true, false, false, start, at, uint32_t(last));
        bind(again);
        ldaxr(0, low, start);
        stlxr(0, T3, low, start);
        cbnz(false, T3, again);
    }
    movImm(start, uint64_t(&unevenLock));
    movImm(low, 1);
    bind(spin);
    ldaxr(2, high, start);
    cbnz(false, high, spin);
    stlxr(2, T3, low, start);
    cbnz(false, T3, spin);
    ldr(log, T3, at);
    eor(true, T3, T3, T0);
    cbnz(true, T3, release);
    str(log, value, at);
    bind(release);
    stlr(2, ZR, start);
    bind(end);
    for (int n = 0; n < 6; n += 2) ldp(free[n], free[n + 1], SP, 8 * n);
    addSubImm(true, false, false, SP, SP, ROOM);
    // Callers look at the lower half only.
    orr(true, T3, T3, T3, LSR, 32);
}

// Changes memory at once and leaves what was there in T0.
void Translator::changeAtOnce(AluOp op, int size, Second by, Reg at) {
    const bool less = op == AluOp::Sub, clears = op == AluOp::And;
    Reg with = by.reg;
    if (by.constant) {
        const uint64_t value = less ? 0 - uint64_t(by.value) : clears ? ~uint64_t(by.value) : uint64_t(by.value);
        movImm(with = T2, size == 8 ? value : uint32_t(value) & uint32_t((1ull << 8 * size) - 1));
    } else if (less) {
        sub(true, with = T2, ZR, by.reg);
    } else if (clears) {
        mvn(true, with = T2, by.reg);
    }
    atomic(clears ? Atomic::Clear : op == AluOp::Or ? Atomic::Set : op == AluOp::Xor ? Atomic::Flip : Atomic::Add, logOf(size), with, T0, at);
}

// Repeats a change until no other thread came in between. It turns T0 into T2. Where it is no more than
// `op` with `by`, newer processors do that at once, and then T2 is anything.
template <typename F> void Translator::lockedChange(const Instruction& i, int size, const F& change, AluOp op, Second by) {
    const Reg at = wholePlace(i);
    const bool atOnce = options.extras.atomics && op != AluOp::Cmp && op != AluOp::Adc && op != AluOp::Sbb;
    evenOrNot(size, at, [this, size, at, change, atOnce, op, by](bool even) {
        if (even && atOnce) return changeAtOnce(op, size, by, at);
        Label again;
        bind(again);
        loadLocked(even, size, at, true);
        const uint8_t all = wanted;
        wanted = 0;
        change();
        wanted = all;
        storeLocked(even, size, T2, at, again);
    }, atOnce);
}

void Translator::alu(const Instruction& i, AluOp op, Second b, bool keepCarry) {
    const int size = i.size;
    const bool needed = op != AluOp::Cmp, locked = i.lock && needed && i.to.kind == Operand::Memory;
    Place at{};
    Reg a = T0, result = T2;
    if (locked) {
        // Inside the loop the carry must not be turned round again each time.
        if (op == AluOp::Adc || op == AluOp::Sbb) carryAsAfter(op == AluOp::Adc ? Carry::Added : Carry::Subtracted);
        lockedChange(i, size, [this, op, size, b] { compute(op, size, T0, b, T2, true); }, op, b);
    } else {
        a = get(i, i.to, size, T0, at);
        if (needed && i.to.kind == Operand::Register && size >= 4) result = HOST[i.to.reg];
    }
    const uint8_t all = wanted;
    const Carry form = carry;
    const bool restore = keepCarry && wants(CF) && wants(ZF | SF | OF);
    if (restore) readFlags(T6);
    if (keepCarry) wanted &= ~CF;
    compute(op, size, a, b, result, needed && !locked, !locked && i.to.kind != Operand::Register);
    wanted = all;
    if (restore) {
        ubfx(false, T6, T6, 29, 1);
        readFlags(FLAGS);
        bfi(false, FLAGS, T6, 29, 1);
        writeFlags(FLAGS);
    }
    if (keepCarry) carry = form;
    if (needed && !locked) set(i, i.to, size, result, at);
}

// ---- Shifts ----

void Translator::shift(const Instruction& i) {
    const int size = i.size, bits = 8 * size, count = int(i.immediate);
    const bool x = size == 8, left = i.kind == uint8_t(ShiftOp::Shl), isSigned = i.kind == uint8_t(ShiftOp::Sar);
    const bool clears = size == 4 && options.wide && i.to.kind == Operand::Register;
    if (!i.byCount && !count) {
        if (clears) mov(false, HOST[i.to.reg], HOST[i.to.reg]);
        return;
    }
    if (i.kind == uint8_t(ShiftOp::Rol) || i.kind == uint8_t(ShiftOp::Ror)) return rotate(i);

    Place at{};
    if (i.kind == uint8_t(ShiftOp::Rcl) || i.kind == uint8_t(ShiftOp::Rcr)) {
        const Reg a = get(i, i.to, size, T0, at);
        str(3, a, STATE, FIELD(argument));
        if (!i.byCount) movImm(T1, uint64_t(count));
        str(3, i.byCount ? COUNT : T1, STATE, FIELD(argument) + 8);
        help(helpRotateThroughCarry, uint32_t(size) | uint32_t(i.kind == uint8_t(ShiftOp::Rcr)) << 8);
        ldr(3, T2, STATE, FIELD(result));
        return set(i, i.to, size, T2, at);
    }

    const Shift kind = left ? LSL : isSigned ? ASR : LSR;
    const Reg a = get(i, i.to, size, T0, at);
    const Reg result = i.to.kind == Operand::Register && size >= 4 ? HOST[i.to.reg] : T2;
    const Reg from = size < 4 && !left ? extended(a, size, isSigned, T1) : a;
    const bool any = wants(CF | PF | ZF | SF | OF), lost = wants(CF | OF);
    const bool overflow = wants(OF) && (i.byCount || count == 1);

    if (i.byCount && !any) {
        shiftBy(x, kind, result, from, COUNT);
        return set(i, i.to, size, result, at);
    }
    Label done;
    if (i.byCount) {
        // Shifting by nothing leaves the flags alone.
        carryAsAfter(Carry::Subtracted);
        logicImm(false, 0, T4, COUNT, x ? 63 : 31);
        if (clears) mov(false, HOST[i.to.reg], HOST[i.to.reg]);
        cbz(false, T4, done);
        if (lost && (size >= 4 || !left)) {
            // The last bit to go.
            if (left) sub(false, T3, ZR, T4);
            else addSubImm(false, true, false, T3, T4, 1);
            shiftBy(x, LSR, T3, from, T3);
            logicImm(false, 0, T3, T3, 1);
        }
    } else if (lost) {
        if (!left) ubfx(x, T3, from, count - 1, 1);
        else if (count <= bits) ubfx(x, T3, from, bits - count, 1);
        else movImm(T3, 0);
    }
    if (overflow && !left && !isSigned) ubfx(x, T5, from, bits - 1, 1);

    if (i.byCount) shiftBy(x, kind, result, from, T4);
    else if (left) lsl(x, result, from, count);
    else if (isSigned) asr(x, result, from, count);
    else lsr(x, result, from, count);

    if (lost && i.byCount && left && size < 4) ubfx(false, T3, result, bits, 1);
    if (overflow && left) {
        ubfx(x, T5, result, bits - 1, 1);
        eor(false, T5, T5, T3);
    }
    if (any) flagsOf(result, size, wants(CF) ? T3 : ZR, overflow && !isSigned ? T5 : ZR);
    set(i, i.to, size, result, at);
    bind(done);
}

void Translator::rotate(const Instruction& i) {
    const int size = i.size, bits = 8 * size, count = int(i.immediate);
    const bool x = size == 8, left = i.kind == uint8_t(ShiftOp::Rol);
    Place at{};
    const Reg a = get(i, i.to, size, T0, at);
    const Reg result = i.to.kind == Operand::Register && size >= 4 ? HOST[i.to.reg] : T2;
    Reg from = a;
    if (size < 4) {
        // Small numbers are repeated until they fill a register, which then turns as a whole.
        ubfx(false, T1, a, 0, bits);
        if (size == 1) bfi(false, T1, T1, 8, 8);
        bfi(false, T1, T1, 16, 16);
        from = T1;
    }
    Label done;
    if (i.byCount) {
        if (wants(CF | OF)) {
            carryAsAfter(Carry::Subtracted);
            logicImm(false, 0, T4, COUNT, x ? 63 : 31);
            if (size == 4 && options.wide && i.to.kind == Operand::Register) mov(false, a, a);
            cbz(false, T4, done);
        }
        if (left) sub(false, T3, ZR, COUNT);
        shiftBy(x, ROR, result, from, left ? T3 : COUNT);
    } else {
        const int width = x ? 64 : 32;
        extr(x, result, from, from, left ? (width - count) % width : count);
    }
    if (wants(CF | OF)) {
        ubfx(x, T3, result, left ? 0 : bits - 1, 1);
        ubfx(x, T5, result, left ? bits - 1 : bits - 2, 1);
        eor(false, T5, T5, T3);
        changeFlags(T3, T5);
    }
    set(i, i.to, size, result, at);
    bind(done);
}

void Translator::shiftDouble(const Instruction& i) {
    const int size = i.size, bits = 8 * size, count = int(i.immediate);
    const bool x = size == 8;
    const bool clears = size == 4 && options.wide && i.to.kind == Operand::Register;
    if (clears) mov(false, HOST[i.to.reg], HOST[i.to.reg]);
    if (!i.byCount && !count) return;
    Place at{};
    const Reg a = get(i, i.to, size, T0, at), other = HOST[i.from.reg];
    const Reg result = i.to.kind == Operand::Register && size >= 4 ? HOST[i.to.reg] : T2;
    Label done;
    if (i.byCount) {
        carryAsAfter(Carry::Subtracted);
        logicImm(false, 0, T4, COUNT, x ? 63 : 31);
        cbz(false, T4, done);
    }
    if (wants(OF)) ubfx(x, T5, a, bits - 1, 1);

    // Of 16 bits, both halves fit in one register.
    Reg from = a;
    if (size == 2) {
        ubfx(false, T1, i.right ? a : other, 0, 16);
        bfi(false, T1, i.right ? other : a, 16, 16);
        from = T1;
    }
    const int width = x ? 64 : 32;
    if (wants(CF)) {
        if (!i.byCount) {
            ubfx(x, T3, from, i.right ? count - 1 : width - count, 1);
        } else {
            if (i.right) addSubImm(false, true, false, T3, T4, 1);
            else sub(false, T3, ZR, T4);
            shiftBy(x, LSR, T3, from, T3);
            logicImm(false, 0, T3, T3, 1);
        }
    }
    if (size == 2) {
        if (!i.byCount) movImm(T4, uint64_t(count));
        shiftBy(false, i.right ? LSR : LSL, T2, T1, T4);
        if (!i.right) lsr(false, T2, T2, 16);
    } else if (!i.byCount) {
        if (i.right) extr(x, result, other, a, count);
        else extr(x, result, a, other, bits - count);
    } else {
        // What comes in moves by one first, so that the rest is never a whole register.
        if (i.right) lsl(x, T6, other, 1);
        else lsr(x, T6, other, 1);
        mvn(false, BRIEF, T4);
        shiftBy(x, i.right ? LSL : LSR, T6, T6, BRIEF);
        shiftBy(x, i.right ? LSR : LSL, BRIEF, a, T4);
        orr(x, result, BRIEF, T6);
    }
    if (wants(OF)) {
        ubfx(x, T1, result, bits - 1, 1);
        eor(false, T5, T5, T1);
    }
    flagsOf(result, size, wants(CF) ? T3 : ZR, wants(OF) ? T5 : ZR);
    set(i, i.to, size, result, at);
    bind(done);
}

// ---- Bits ----

void Translator::bitTest(const Instruction& i) {
    const int size = i.size, bits = 8 * size, log = logOf(size);
    const bool x = size == 8, constant = i.from.kind == Operand::Immediate;
    const bool changes = i.kind != uint8_t(BitOp::Test), inMemory = i.to.kind == Operand::Memory;
    const int number = int(i.immediate);
    Reg index = constant ? ZR : HOST[i.from.reg];

    Reg base = ZR;
    if (inMemory) {
        base = wholePlace(i);
        if (!constant) {
            // The number may reach far beyond the operand, in both directions.
            sbfx(true, T4, index, log + 3, bits - log - 3);
            add(i.address.wide, PLACE, base, T4, LSL, log);
            base = PLACE;
        }
    }
    if (!constant && size == 2) {
        ubfx(false, T5, index, 0, 4);
        index = T5;
    }
    const int kind = i.kind == uint8_t(BitOp::Set) ? 1 : i.kind == uint8_t(BitOp::Reset) ? 0 : 2;
    const auto change = [this, kind, constant, x, number, index](Reg from, Reg to) {
        if (constant) {
            const uint64_t bit = 1ull << number;
            logicImm(x, kind, to, from, kind ? bit : x ? ~bit : uint32_t(~bit));
        } else {
            movImm(T1, 1);
            shiftBy(x, LSL, T1, T1, index);
            logic(x, kind, to, from, T1, LSL, 0, kind == 0);
        }
    };
    const auto test = [&](Reg from) {
        if (!wants(CF)) return;
        if (constant) {
            ubfx(x, T3, from, number, 1);
        } else {
            shiftBy(x, LSR, T3, from, index);
            logicImm(false, 0, T3, T3, 1);
        }
    };

    if (inMemory && changes && i.lock) {
        const bool atOnce = options.extras.atomics;
        evenOrNot(size, base, [this, size, base, change, atOnce, x, kind, constant, number, index](bool even) {
            if (even && atOnce) {
                movImm(T1, constant ? 1ull << number : 1);
                if (!constant) shiftBy(x, LSL, T1, T1, index);
                return atomic(kind == 0 ? Atomic::Clear : kind == 1 ? Atomic::Set : Atomic::Flip, logOf(size), T1, T0, base);
            }
            Label again;
            bind(again);
            loadLocked(even, size, base, true);
            change(T0, T2);
            storeLocked(even, size, T2, base, again);
        }, atOnce);
        test(T0);
    } else if (inMemory) {
        load(size, T0, {base, 0}, ordered(i));
        test(T0);
        if (changes) {
            change(T0, T2);
            store(size, T2, {base, 0}, ordered(i));
        }
    } else {
        const Reg a = HOST[i.to.reg];
        test(a);
        if (changes) {
            const Reg result = size >= 4 ? a : T2;
            change(a, result);
            set(i, i.to, size, result, {});
        }
    }
    if (wants(CF)) changeFlags(T3);
}

void Translator::scan(const Instruction& i) {
    const int size = i.size, bits = 8 * size;
    const bool x = size == 8;
    Place at{};
    Reg from = get(i, i.from, size, T0, at);
    if (i.op == Op::CountBits) {
        from = extended(from, size, false, T1);
        toVector(V0, from);
        countBits(V0, V0);
        addAcross(V0, V0);
        fromVector(T2, V0);
        flagsOf(T2, 4);
        if (wants(PF)) movImm(PARITY, 1);
        if (wants(AF)) movImm(ADJUST, 0);
        return set(i, i.to, size, T2, at);
    }
    if (i.op == Op::TrailingZeros || i.op == Op::LeadingZeros) {
        if (size == 2) {
            // A one just past the end stops the count there.
            if (i.op == Op::TrailingZeros) {
                logicImm(false, 1, T1, from, 0x10000);
            } else {
                lsl(false, T1, from, 16);
                logicImm(false, 1, T1, T1, 0x8000);
            }
            from = T1;
        }
        if (i.op == Op::TrailingZeros) {
            rbit(x, T2, from);
            from = T2;
        }
        clz(x, T2, from);
        lsr(false, T3, T2, logOf(size) + 3);
        flagsOf(T2, 4, T3);
        return set(i, i.to, size, T2, at);
    }
    if (size == 2) from = extended(from, 2, false, T1);
    if (i.op == Op::ScanForward) {
        rbit(x, T2, from);
        clz(x, T2, T2);
    } else {
        clz(x, T2, from);
        logicImm(false, 2, T2, T2, x ? 63 : 31);
    }
    // Without a single one there is nothing to tell, and the register stays as it was.
    cmp(x, from, ZR);
    carry = Carry::Subtracted;
    csel(bits == 64, T2, T2, HOST[i.to.reg], NE);
    set(i, i.to, size, T2, at);
}

// ---- Multiplying and dividing ----

void Translator::multiply(const Instruction& i) {
    const int size = i.size;
    const bool flags = wants(CF | OF);
    Place at{};
    // Both flags tell that the upper half of the result matters. The comparison before this says so.
    const auto tell = [&] {
        ccmp(false, ZR, ZR, 1, EQ);
        carry = Carry::Subtracted;
    };
    if (i.op == Op::Imul) {
        const Reg a = get(i, i.from, size, T0, at);
        const Reg to = HOST[i.to.reg];
        Reg b = to;
        if (i.fromSize) {
            movImm(T1, size == 8 ? uint64_t(i.immediate) : uint32_t(i.immediate));
            b = T1;
        }
        if (!flags) {
            const Reg result = size >= 4 ? to : T2;
            mul(size == 8, result, a, b);
            return set(i, i.to, size, result, at);
        }
        if (size == 8) {
            mulHigh(true, T3, a, b);
            mul(true, T2, a, b);
            addSub(true, true, true, ZR, T3, T2, ASR, 63);
        } else if (size == 4) {
            mulLong(true, T2, a, b);
            cmpSigned(true, T2, T2, 2);
        } else {
            sbfx(false, T2, a, 0, 16);
            sbfx(false, T3, b, 0, 16);
            mul(false, T2, T2, T3);
            cmpSigned(false, T2, T2, 1);
        }
        tell();
        return set(i, i.to, size, T2, at);
    }

    const bool isSigned = i.op == Op::ImulWide;
    const Reg low = HOST[0], high = HOST[2];
    const Reg b = get(i, i.to, size, T0, at);
    if (size == 8) {
        mulHigh(isSigned, T3, low, b);
        mul(true, low, low, b);
        mov(true, high, T3);
        if (!flags) return;
        if (isSigned) addSub(true, true, true, ZR, high, low, ASR, 63);
        else cmp(true, high, ZR);
        return tell();
    }
    if (size == 4) {
        mulLong(isSigned, T2, low, b);
        mov(false, low, T2);
        lsr(true, high, T2, 32);
        if (!flags) return;
        if (isSigned) cmpSigned(true, T2, T2, 2);
        else cmp(false, high, ZR);
        return tell();
    }
    const int bits = 8 * size;
    extended(low, size, isSigned, T1);
    extended(b, size, isSigned, T2);
    mul(false, T2, T1, T2);
    bfi(options.wide, low, T2, 0, 16);
    lsr(false, T3, T2, bits);
    if (size == 2) bfi(options.wide, high, T3, 0, 16);
    if (!flags) return;
    if (isSigned) cmpSigned(false, T2, T2, size == 1 ? 0 : 1);
    else cmp(false, T3, ZR);
    tell();
}

void Translator::divide(const Instruction& i) {
    const int size = i.size, bits = 8 * size;
    const bool isSigned = i.op == Op::Idiv;
    const Reg low = HOST[0], high = HOST[2];
    const uint64_t pc = i.pc;
    Place at{};
    const Reg given = get(i, i.to, size, T0, at);
    if (size == 8) {
        // Mostly the upper half says nothing new. The flags are lost either way, and both ways must
        // meet with them in the same form.
        carryAsAfter(Carry::Subtracted);
        Label* const back = wayBack();
        Label& whole = atEnd([this, back, given, isSigned, pc] {
            Label good;
            str(3, given, STATE, FIELD(argument));
            help(helpDivide, isSigned);
            ldr(2, T0, STATE, FIELD(fault));
            cbz(false, T0, good);
            leave(Stop::DivideError, pc);
            bind(good);
            b(*back);
        });
        if (isSigned) {
            asr(true, T1, low, 63);
            sub(true, T1, T1, high);
            cbnz(true, T1, whole);
            // Neither by nothing, nor by -1, which may give more than fits.
            addSubImm(true, false, false, T1, given, 1);
            lsr(true, T1, T1, 1);
            cbz(true, T1, whole);
        } else {
            cbnz(true, high, whole);
            cbz(true, given, whole);
        }
        Assembler::divide(true, isSigned, T3, low, given);
        msub(true, high, T3, given, low);
        mov(true, low, T3);
        return bind(*back);
    }
    Label& error = atEnd([this, pc] { leave(Stop::DivideError, pc); });
    Label done;

    const Reg by = extended(given, size, isSigned, T2);
    cbz(false, by, error);
    const bool x = size == 4;
    if (size == 1) {
        if (isSigned) sbfx(false, T1, low, 0, 16);
        else ubfx(false, T1, low, 0, 16);
    } else if (size == 2) {
        ubfx(false, T1, low, 0, 16);
        bfi(false, T1, high, 16, 16);
    } else {
        if (!isSigned) {
            // Mostly there is no upper half, and then a much shorter division does.
            Label whole;
            cbnz(false, high, whole);
            Assembler::divide(false, false, T3, low, by);
            msub(false, high, T3, by, low);
            mov(false, low, T3);
            b(done);
            bind(whole);
        }
        mov(false, T1, low);
        bfi(true, T1, high, 32, 32);
    }
    Assembler::divide(x, isSigned, T3, T1, by);
    if (isSigned) {
        sbfx(x, T4, T3, 0, bits);
        sub(x, T4, T4, T3);
    } else {
        lsr(x, T4, T3, bits);
    }
    cbnz(x, T4, error);
    msub(x, T4, T3, by, T1);
    if (size == 1) {
        bfi(options.wide, low, T3, 0, 8);
        bfi(options.wide, low, T4, 8, 8);
    } else if (size == 2) {
        bfi(options.wide, low, T3, 0, 16);
        bfi(options.wide, high, T4, 0, 16);
    } else {
        mov(false, low, T3);
        mov(false, high, T4);
    }
    bind(done);
}

// ---- Exchanges ----

void Translator::exchange(const Instruction& i) {
    const int size = i.size;
    Place at{};
    if (i.to.kind == Operand::Memory) {
        const Reg value = get(i, i.from, size, T1, at);
        const Reg base = wholePlace(i);
        const bool atOnce = options.extras.atomics;
        evenOrNot(size, base, [this, size, base, value, atOnce](bool even) {
            if (even && atOnce) return atomic(Atomic::Swap, logOf(size), value, T0, base);
            Label again;
            bind(again);
            loadLocked(even, size, base, true);
            storeLocked(even, size, value, base, again);
        }, atOnce);
        return set(i, i.from, size, T0, at);
    }
    mov(true, T0, get(i, i.to, size, T0, at));
    const Reg other = get(i, i.from, size, T1, at);
    if (size == 4) mov(false, HOST[i.to.reg], other);
    else set(i, i.to, size, other, at);
    set(i, i.from, size, T0, at);
}

void Translator::compareExchange(const Instruction& i) {
    const int size = i.size, bits = 8 * size;
    const bool x = size == 8;
    const Reg expected = HOST[0];
    const Operand accumulator = Operand::of(0);
    Place at{};
    const Reg value = get(i, i.from, size, T1, at);
    const auto differs = [this, x, size, bits](Reg with) {
        eor(x, T3, T0, with);
        if (size < 4) ubfx(false, T3, T3, 0, bits);
    };
    Label end;
    if (i.lock && i.to.kind == Operand::Memory) {
        const Reg base = wholePlace(i);
        const bool atOnce = options.extras.atomics;
        evenOrNot(size, base, [this, size, base, value, differs, x, atOnce](bool even) {
            if (even && atOnce) {
                mov(true, T0, expected);
                return compareSwap(logOf(size), T0, value, base);
            }
            Label again, failed;
            bind(again);
            loadLocked(even, size, base, false);
            differs(expected);
            cbnz(x, T3, failed);
            storeLocked(even, size, value, base, again);
            bind(failed);
        }, atOnce);
        compute(AluOp::Cmp, size, expected, {false, 0, T0}, T2, false);
        differs(expected);
        cbz(x, T3, end);
        set(i, accumulator, size, T0, at);
        bind(end);
        return;
    }
    Label failed;
    mov(true, T0, get(i, i.to, size, T0, at));
    compute(AluOp::Cmp, size, expected, {false, 0, T0}, T2, false);
    differs(expected);
    cbnz(x, T3, failed);
    // Only what is really written loses its upper half, but then even if the value stays the same.
    if (size == 4 && i.to.kind == Operand::Register) mov(false, HOST[i.to.reg], value);
    else set(i, i.to, size, value, at);
    b(end);
    bind(failed);
    set(i, accumulator, size, T0, at);
    bind(end);
}

void Translator::compareExchangePair(const Instruction& i) {
    const Reg base = wholePlace(i);
    if (i.size == 4) {
        const Reg low = HOST[0], high = HOST[2];
        mov(false, T4, low);
        bfi(true, T4, high, 32, 32);
        mov(false, T1, HOST[3]);
        bfi(true, T1, HOST[1], 32, 32);
        const bool atOnce = options.extras.atomics;
        evenOrNot(8, base, [this, base, atOnce](bool even) {
            Label again, failed, end;
            bind(again);
            if (even && atOnce) {
                mov(true, T0, T4);
                compareSwap(3, T0, T1, base);
            } else {
                loadLocked(even, 8, base, false);
            }
            sub(true, T3, T0, T4);
            cbnz(true, T3, failed);
            if (!even || !atOnce) storeLocked(even, 8, T1, base, again);
            movImm(T5, 1);
            b(end);
            bind(failed);
            movImm(T5, 0);
            mov(false, low, T0);
            lsr(true, high, T0, 32);
            bind(end);
        }, atOnce);
        return changeZero(T5);
    }
    Label again, failed, end;
    bind(again);
    ldaxp(T0, T1, base);
    eor(true, T2, T0, HOST[0]);
    eor(true, T3, T1, HOST[2]);
    orr(true, T2, T2, T3);
    cbnz(true, T2, failed);
    stlxp(T3, HOST[3], HOST[1], base);
    cbnz(false, T3, again);
    movImm(T5, 1);
    b(end);
    bind(failed);
    // Both halves are of one moment only if they can be stored back, on ARM before 8.4.
    stlxp(T3, T0, T1, base);
    cbnz(false, T3, again);
    movImm(T5, 0);
    mov(true, HOST[0], T0);
    mov(true, HOST[2], T1);
    bind(end);
    barrier();
    changeZero(T5);
}

void Translator::exchangeAdd(const Instruction& i) {
    const int size = i.size;
    Place at{};
    const Second value = {false, 0, get(i, i.from, size, T1, at)};
    if (i.lock && i.to.kind == Operand::Memory) {
        lockedChange(i, size, [this, size, value] { compute(AluOp::Add, size, T0, value, T2, true); }, AluOp::Add, value);
        compute(AluOp::Add, size, T0, value, T2, false);
        return set(i, i.from, size, T0, at);
    }
    mov(true, T0, get(i, i.to, size, T0, at));
    compute(AluOp::Add, size, T0, value, T2, true);
    set(i, i.from, size, T0, at);
    set(i, i.to, size, T2, at);
}

// ---- The stack and strings ----

void Translator::push(int size, Reg value) {
    if (value == STACK) {
        mov(true, BRIEF, STACK);
        value = BRIEF;
    }
    strPre(logOf(size), value, STACK, -size);
}

void Translator::pop(int size, Reg to) { ldrPost(logOf(size), to, STACK, size); }

// T6 holds the direction.
void Translator::step(const Instruction& i, Reg pointer) { add(options.wide, pointer, pointer, T6, LSL, logOf(i.size)); }

void Translator::copyOrFill(const Instruction& i) {
    const int size = i.size, log = logOf(size);
    const bool x = options.wide, copies = i.op == Op::MoveString;
    const Reg value = copies ? T0 : HOST[0];
    Label done, back, backwards, each, one, many, few, finish;
    cbz(x, COUNT, done);
    // Loads before this are ordered themselves, and so are stores after it.
    if (ordered(i)) barrierBeforeStore();
    ldr(2, T6, STATE, FIELD(direction));
    tbnz(T6, 31, back);
    if (copies) {
        // Where the copy runs closely behind itself, it repeats a pattern, and big steps would not.
        sub(true, T0, DESTINATION, SOURCE);
        lsr(true, T0, T0, 5);
        cbz(true, T0, each);
    }
    if (!copies) fill(log, V0, HOST[0]);
    lsr(true, T1, COUNT, 5 - log);
    cbz(true, T1, few);
    bind(many);
    // The pointers move only after the memory was reached, in case that stops the program.
    if (copies) ldpQ(V0, V1, SOURCE, 0);
    stpQ(V0, copies ? V1 : V0, DESTINATION, 0);
    if (copies) addSubImm(true, false, false, SOURCE, SOURCE, 32);
    addSubImm(true, false, false, DESTINATION, DESTINATION, 32);
    addSubImm(x, true, false, COUNT, COUNT, uint32_t(32 >> log));
    addSubImm(true, true, false, T1, T1, 1);
    cbnz(true, T1, many);
    // Less than 32 bytes are left, and are taken in ever smaller steps.
    bind(few);
    for (int part = 4; part >= log; part--) {
        Label skip;
        tbz(COUNT, part - log, skip);
        if (part > 3) {
            if (copies) ldrV(4, V0, SOURCE, 0);
            strV(4, V0, DESTINATION, 0);
        } else {
            if (copies) ldr(part, T0, SOURCE);
            else fromVector64(T0, V0);
            str(part, T0, DESTINATION);
        }
        if (copies) addSubImm(true, false, false, SOURCE, SOURCE, 1u << part);
        addSubImm(true, false, false, DESTINATION, DESTINATION, 1u << part);
        addSubImm(x, true, false, COUNT, COUNT, 1u << (part - log));
        bind(skip);
    }
    b(finish);
    bind(each);
    cbz(x, COUNT, finish);
    bind(one);
    if (copies) ldr(log, T0, SOURCE);
    strPost(log, value, DESTINATION, size);
    if (copies) addSubImm(true, false, false, SOURCE, SOURCE, uint32_t(size));
    addSubImm(x, true, false, COUNT, COUNT, 1);
    cbnz(x, COUNT, one);
    b(finish);
    bind(back);
    bind(backwards);
    if (copies) ldr(log, T0, SOURCE);
    strPost(log, value, DESTINATION, -size);
    if (copies) addSubImm(true, true, false, SOURCE, SOURCE, uint32_t(size));
    addSubImm(x, true, false, COUNT, COUNT, 1);
    cbnz(x, COUNT, backwards);
    bind(finish);
    if (ordered(i) && copies) barrierAfterLoad();
    bind(done);
}

void Translator::string(const Instruction& i) {
    const int size = i.size;
    const bool x = options.wide, repeats = i.repeat || i.repeatNot;
    if (i.address.segment >= 0) return leave(Stop::Unknown, i.pc);
    if (repeats && (i.op == Op::MoveString || i.op == Op::StoreString)) return copyOrFill(i);
    const bool compares = i.op == Op::ScanString || i.op == Op::CompareString;
    Label done, out, again;
    if (repeats) {
        if (compares) carryAsAfter(Carry::Subtracted);
        cbz(x, COUNT, done);
    }
    ldrs(true, 2, T6, STATE, FIELD(direction));
    bind(again);
    Reg a = HOST[0];
    if (i.op == Op::MoveString || i.op == Op::LoadString || i.op == Op::CompareString) {
        a = T0;
        load(size, a, {SOURCE, 0}, ordered(i));
    }
    if (compares) load(size, T1, {DESTINATION, 0}, ordered(i));
    else if (i.op != Op::LoadString) store(size, a, {DESTINATION, 0}, ordered(i));
    if (a == T0) step(i, SOURCE);
    if (i.op != Op::LoadString) step(i, DESTINATION);
    if (repeats) {
        addSubImm(x, true, false, COUNT, COUNT, 1);
        if (compares) {
            eor(size == 8, T3, a, T1);
            if (size < 4) ubfx(false, T3, T3, 0, 8 * size);
            if (i.repeat) cbnz(size == 8, T3, out);
            else cbz(size == 8, T3, out);
        }
        cbnz(x, COUNT, again);
    }
    bind(out);
    if (compares) compute(AluOp::Cmp, size, a, {false, 0, T1}, T2, false);
    if (i.op == Op::LoadString) set(i, Operand::of(0), size, a, {});
    bind(done);
}

// ---- One instruction ----

void Translator::write(const Instruction& i) {
    const int size = i.size;
    const bool x = size == 8;
    const int stack = options.wide ? 8 : 4;
    Place at{};
    switch (i.op) {
        case Op::Alu: {
            const Second b = second(i, size, T1, at);
            return alu(i, AluOp(i.kind), b, false);
        }
        case Op::Test: {
            const Reg a = get(i, i.to, size, T0, at);
            const Second b = second(i, size, T1, at);
            return compute(AluOp::And, size, a, b, T2, false);
        }
        case Op::Inc: return alu(i, AluOp::Add, {true, 1, ZR}, true);
        case Op::Dec: return alu(i, AluOp::Sub, {true, 1, ZR}, true);
        case Op::Neg: {
            if (i.lock && i.to.kind == Operand::Memory) {
                lockedChange(i, size, [this, x] { sub(x, T2, ZR, T0); });
                return compute(AluOp::Sub, size, ZR, {false, 0, T0}, T2, false);
            }
            const Reg a = get(i, i.to, size, T0, at);
            const Reg result = i.to.kind == Operand::Register && size >= 4 ? a : T2;
            compute(AluOp::Sub, size, ZR, {false, 0, a}, result, true);
            return set(i, i.to, size, result, at);
        }
        case Op::Not: {
            if (i.lock && i.to.kind == Operand::Memory) return lockedChange(i, size, [this, x] { mvn(x, T2, T0); });
            const Reg a = get(i, i.to, size, T0, at);
            const Reg result = i.to.kind == Operand::Register && size >= 4 ? a : T2;
            mvn(x, result, a);
            return set(i, i.to, size, result, at);
        }
        case Op::Mov: {
            if (i.to.kind == Operand::Memory) {
                const Reg value = i.from.kind == Operand::Immediate && !i.immediate ? ZR : get(i, i.from, size, T1, at);
                return store(size, value, place(i, size), ordered(i));
            }
            const Reg to = HOST[i.to.reg];
            if (size >= 4 && i.from.kind == Operand::Immediate) return movImm(to, x ? uint64_t(i.immediate) : uint32_t(i.immediate));
            if (size >= 4 && i.from.kind == Operand::Memory) return load(size, to, place(i, size), ordered(i));
            const Reg from = get(i, i.from, size, T1, at);
            // Even onto itself this clears the upper half.
            if (size == 4 && options.wide) return mov(false, to, from);
            return set(i, i.to, size, from, at);
        }
        case Op::MoveZero: case Op::MoveSign: {
            const bool isSigned = i.op == Op::MoveSign;
            const Reg to = size >= 4 ? HOST[i.to.reg] : T2;
            if (i.from.kind == Operand::Memory) {
                at = place(i, i.fromSize);
                if (!isSigned) {
                    load(i.fromSize, to, at, ordered(i));
                } else if (ordered(i)) {
                    load(i.fromSize, T2, at, true);
                    sbfx(x, to, T2, 0, 8 * i.fromSize);
                } else {
                    ldrs(x, logOf(i.fromSize), to, at.base, at.offset);
                }
            } else {
                const int low = i.from.kind == Operand::High ? 8 : 0;
                if (isSigned) sbfx(x, to, HOST[i.from.reg], low, 8 * i.fromSize);
                else ubfx(x, to, HOST[i.from.reg], low, 8 * i.fromSize);
            }
            return size < 4 ? set(i, i.to, size, to, at) : void();
        }
        case Op::Lea: {
            const Address& a = i.address;
            const Reg to = HOST[i.to.reg];
            const bool wideSum = a.wide && x;
            // Segments play no part here, and what does not fit is cut off.
            if (size >= 4 && !a.relative && !a.small && a.index < 0 && a.base >= 0 && a.wide == options.wide) {
                if (a.offset) return constantAdd(wideSum, false, false, to, HOST[a.base], a.offset, BRIEF);
                return mov(wideSum, to, HOST[a.base]);
            }
            Instruction plain = i;
            plain.address.segment = -1;
            return set(i, i.to, size, wholePlace(plain), at);
        }
        case Op::Push: {
            if (i.from.kind == Operand::Immediate && !i.immediate) return push(size, ZR);
            return push(size, get(i, i.from, size, T0, at));
        }
        case Op::Pop:
            if (i.to.kind == Operand::Register && size >= 4 && i.to.reg != 4) return pop(size, HOST[i.to.reg]);
            pop(size, T0);
            // The address is worked out with the stack as it is afterwards.
            if (i.to.kind == Operand::Memory) at = place(i, size);
            return set(i, i.to, size, T0, at);
        case Op::PushAll:
            mov(true, T0, STACK);
            for (int r = 0; r < 8; r++) push(4, r == 4 ? T0 : HOST[r]);
            return;
        case Op::PopAll:
            for (int r = 7; r >= 0; r--) pop(4, r == 4 ? T0 : HOST[r]);
            return;
        case Op::Leave:
            mov(true, STACK, FRAME);
            return pop(stack, FRAME);
        case Op::Shift: return shift(i);
        case Op::ShiftDouble: return shiftDouble(i);
        case Op::BitTest: return bitTest(i);
        case Op::ScanForward: case Op::ScanReverse: case Op::TrailingZeros: case Op::LeadingZeros: case Op::CountBits:
            return scan(i);
        case Op::SwapBytes: return rev(x, HOST[i.to.reg], HOST[i.to.reg]);
        case Op::Mul: case Op::ImulWide: case Op::Imul: return multiply(i);
        case Op::Div: case Op::Idiv: return divide(i);
        case Op::Exchange: return exchange(i);
        case Op::CompareExchange: return compareExchange(i);
        case Op::CompareExchangePair: return compareExchangePair(i);
        case Op::ExchangeAdd: return exchangeAdd(i);
        case Op::Widen:
            if (size == 2) {
                sbfx(false, T0, HOST[0], 0, 8);
                return set(i, Operand::of(0), 2, T0, at);
            }
            return sbfx(x, HOST[0], HOST[0], 0, size * 4);
        case Op::WidenPair:
            if (size == 2) {
                sbfx(false, T0, HOST[0], 15, 1);
                return set(i, Operand::of(2), 2, T0, at);
            }
            return asr(x, HOST[2], HOST[0], size * 8 - 1);
        case Op::MoveIf: {
            const Reg value = get(i, i.from, size, T1, at), to = HOST[i.to.reg];
            if (i.kind >> 1 == 5) {
                Label skip;
                if (size == 4 && options.wide) mov(false, to, to);
                oddParity(T0);
                if (i.kind & 1) tbz(T0, 0, skip);
                else tbnz(T0, 0, skip);
                set(i, i.to, size, value, at);
                return bind(skip);
            }
            const Cond c = condition(i.kind);
            const Reg result = size >= 4 ? to : T2;
            csel(x, result, value, to, c);
            return set(i, i.to, size, result, at);
        }
        case Op::SetIf:
            if (i.kind >> 1 == 5) {
                oddParity(T0);
                logicImm(false, 0, T0, T0, 1);
                if (!(i.kind & 1)) logicImm(false, 2, T0, T0, 1);
            } else {
                cset(T0, condition(i.kind));
            }
            if (i.to.kind == Operand::Memory) at = place(i, 1);
            return set(i, i.to, 1, T0, at);
        case Op::JumpIf: return branchIf(i, false, i.target);
        case Op::Loop: {
            Label& taken = wayTo(i.target);
            addSubImm(options.wide, true, false, COUNT, COUNT, 1);
            if (i.kind == 2) return cbnz(options.wide, COUNT, taken);
            Label skip;
            cbz(options.wide, COUNT, skip);
            b(i.kind == 1 ? EQ : NE, taken);
            return bind(skip);
        }
        case Op::JumpIfZeroCount: return cbz(x, COUNT, wayTo(i.target));
        case Op::Jump: return go(i.target);
        case Op::JumpTo: return goTo(get(i, i.from, size, T1, at));
        case Op::Call:
            movImm(T0, i.next());
            push(stack, T0);
            return callTo(i.target, i.next());
        case Op::CallTo: {
            const Reg to = get(i, i.from, size, T4, at);
            if (to != T4) mov(true, T4, to);
            movImm(T0, i.next());
            push(stack, T0);
            Label back;
            noteCall(i.next(), back);
            goTo(T4, true);
            bind(back);
            return comeBack(i.next());
        }
        case Op::Return:
            pop(stack, PLACE);
            if (i.immediate) constantAdd(options.wide, false, false, STACK, STACK, i.immediate, BRIEF);
            return goBack();
        case Op::MoveString: case Op::StoreString: case Op::LoadString: case Op::ScanString: case Op::CompareString:
            return string(i);
        case Op::Translate:
            ubfx(true, T0, HOST[0], 0, 8);
            add(options.wide, PLACE, HOST[3], T0);
            load(1, T0, {PLACE, 0}, ordered(i));
            return set(i, Operand::of(0), 1, T0, at);
        case Op::PushFlags: return help(helpFlagsToStack, uint32_t(size));
        case Op::PopFlags: return help(helpFlagsFromStack, uint32_t(size));
        case Op::LoadAh: return help(helpLoadAh, 0);
        case Op::StoreAh: return help(helpStoreAh, 0);
        case Op::ClearCarry: return changeFlags(ZR);
        case Op::SetCarry:
            if (!wants(CF)) return;
            movImm(T0, 1);
            return changeFlags(T0);
        case Op::FlipCarry:
            // It is enough to read it the other way round from here on.
            carry = carry == Carry::Added ? Carry::Subtracted : Carry::Added;
            return;
        case Op::ClearDirection: case Op::SetDirection:
            movImm(T0, i.op == Op::SetDirection ? 0xFFFFFFFF : 1);
            return str(2, T0, STATE, FIELD(direction));
        case Op::CpuId: return help(helpCpuId, uint32_t(options.wide) | uint32_t(options.avx) << 1);
        case Op::TimeStamp: return help(helpTimeStamp, uint32_t(i.kind));
        // One is for loads alone and one for stores alone.
        case Op::Fence: return i.kind == 5 ? barrierAfterLoad() : i.kind == 7 ? barrierBeforeStore() : barrier();
        // F3 90 is pause: what spins gives way for a moment, as it does there.
        case Op::Nop: if (i.kind == 1) pause(); return;
        case Op::Breakpoint: return leave(Stop::Breakpoint, i.next());
        case Op::Interrupt:
            movImm(T0, uint64_t(i.immediate));
            str(3, T0, STATE, FIELD(argument));
            return leave(Stop::Interrupt, i.next());
        case Op::Syscall: return leave(Stop::Syscall, i.next());
        case Op::Trap: return leave(Stop::Trap, i.pc);
        case Op::Unknown: return leave(Stop::Unknown, i.pc);
        case Op::Vector: return vector(i);
        case Op::Wide: return wideVector(i);
        case Op::Bits: return bits(i);
        case Op::ControlRegister: return help(helpControlRegister, options.wide);
        case Op::Float: return floating(i);
        case Op::RestoreFloat: return restoreFloat(i);
        case Op::SwapMove: {
            const Reg from = get(i, i.from, size, T0, at);
            rev(x, T2, from);
            if (size == 2) lsr(false, T2, T2, 16);
            if (i.to.kind == Operand::Memory) at = place(i, size);
            return set(i, i.to, size, T2, at);
        }
        case Op::CheckSum: {
            const Reg from = get(i, i.from, size, T0, at);
            if (options.extras.checkSum) return checkSum(logOf(size), HOST[i.to.reg], HOST[i.to.reg], from);
            str(3, from, STATE, FIELD(argument));
            mov(false, T1, HOST[i.to.reg]);
            str(3, T1, STATE, FIELD(argument) + 8);
            help(helpCheckSum, uint32_t(size));
            return ldr(3, HOST[i.to.reg], STATE, FIELD(result));
        }
        case Op::Enter:
            push(stack, FRAME);
            mov(true, FRAME, STACK);
            return constantAdd(options.wide, true, false, STACK, STACK, i.immediate, BRIEF);
        case Op::Decimal: return help(helpDecimal, uint32_t(i.code) << 8 | uint32_t(i.immediate & 0xFF));
    }
}

// A jump on a condition, or if it is turned, on the opposite.
void Translator::branchIf(const Instruction& i, bool turned, uint64_t to) {
    if (i.kind >> 1 == 5) {
        oddParity(T0);
        return ifBit(bool(i.kind & 1) != turned, T0, 0, wayTo(to));
    }
    // This may change the form of the carry, so it comes before the way is chosen.
    const Cond c = condition(i.kind ^ int(turned));
    b(c, wayTo(to));
}

void Translator::mark(uint64_t pc) {
    current = pc;
    std::vector<Part>& all = parts[cold];
    const uint32_t* const at = this->Assembler::code;
    if (all.empty() || pc < all.back().pc || pc - all.back().pc >= 1 << 10 || at - all.back().from >= 1 << 16) {
        all.push_back({at, pc, uint32_t(marks[cold].size())});
    }
    Mark m{};
    m.word = uint32_t(at - all.back().from) & 0xFFFF;
    m.pc = uint32_t(pc - all.back().pc) & 0x3FF;
    m.top = uint32_t(top) & 7;
    m.added = carry == Carry::Added;
    uint32_t whose = 0;
    for (int r = 0; r < 16; r++) if (waiting[r] >= 0) whose |= uint32_t(32 | (waitingSize[r] == 8 ? 16 : 0) | r) << 6 * (waiting[r] - WAITING);
    m.waiting = whose & 0xFFFFFF;
    marks[cold].push_back(m);
}

// Whether an instruction puts anything into the frame register.
static bool setsFrame(const Instruction& i) {
    if (i.op == Op::Leave || i.op == Op::PopAll || i.op == Op::Enter) return true;
    if ((i.op == Op::Exchange || i.op == Op::ExchangeAdd) && i.from.kind == Operand::Register && i.from.reg == 5) return true;
    if (i.op == Op::Bits && i.first == 5) return true;
    return i.to.kind == Operand::Register && i.to.reg == 5 && i.op != Op::Test && i.op != Op::Push &&
        !(i.op == Op::Alu && i.kind == uint8_t(AluOp::Cmp)) && !(i.op == Op::BitTest && !i.kind);
}

// Whether a function lets the frame register point to the stack at `pc`: it kept that register and maybe
// others there before, and nothing of its own lies there yet.
bool Translator::beginsFrame(uint64_t pc) {
    constexpr uint64_t BEFORE = 64;
    for (uint64_t back = BEFORE; back; back--) {
        size_t size;
        const uint8_t* const first = read(pc - back, size, true);
        if (!size) continue;
        // It starts by keeping the register, or by noting in another one where the stack is.
        const bool notes = options.wide && size >= 3 && ((first[0] == 0x48 && first[1] == 0x8B && first[2] == 0xC4) || (first[0] == 0x4C && first[1] == 0x8B && first[2] == 0xDC));
        if (*first != 0x55 && !notes) continue;
        uint32_t stack = 1u << 4;
        bool kept = false;
        for (uint64_t at = pc - back; at <= pc;) {
            const uint8_t* const bytes = read(at, size, true);
            const Instruction i = decode(bytes, size, at, options.wide);
            const bool full = i.size == (options.wide ? 8 : 4), moves = i.op == Op::Mov && i.from.kind == Operand::Register;
            if (at == pc) {
                if (!kept || !full || i.to.kind != Operand::Register || i.to.reg != 5) break;
                const Address& a = i.address;
                if (moves && stack >> i.from.reg & 1) return true;
                if (i.op == Op::Lea && a.base >= 0 && a.index < 0 && a.offset < 0 && a.wide == options.wide && stack >> a.base & 1) return true;
                break;
            }
            if (i.op == Op::Push) kept |= i.from.kind == Operand::Register && i.from.reg == 5;
            else if (moves && full && i.from.reg == 4 && i.to.kind == Operand::Register && i.to.reg != 5) stack |= 1u << i.to.reg;
            else if (i.op != Op::Mov || i.to.kind != Operand::Memory) break;
            at = i.next();
        }
    }
    return false;
}

// Follows a function up to `pc`. It has its frame all the way there, but for its ends: behind one of
// those it only goes on if something before jumps that far.
bool Translator::reaches(Body& body, uint64_t pc) {
    uint64_t before = body.to;
    while (body.to < pc) {
        before = body.to;
        size_t size;
        const uint8_t* const bytes = read(body.to, size, true);
        const Instruction i = decode(bytes, size, body.to, options.wide);
        const bool jumps = i.op == Op::Jump || i.op == Op::JumpIf || i.op == Op::Loop || i.op == Op::JumpIfZeroCount;
        // Who has given the register back jumps to another function.
        if (jumps && !body.left && i.target > body.reach) body.reach = i.target;
        if (i.op == Op::Return || i.op == Op::Jump || i.op == Op::JumpTo || i.op == Op::Breakpoint) {
            body.left = false;
            body.open = i.next() <= body.reach;
        } else if (i.op == Op::Unknown || (body.left && i.op != Op::Pop)) {
            body.open = false;
        } else if (i.op == Op::Leave || (i.op == Op::Pop && i.to.kind == Operand::Register && i.to.reg == 5)) {
            body.left = true;
        } else if (setsFrame(i)) {
            body.open = false;
        }
        if (!body.open) return false;
        body.to = i.next();
    }
    if (body.to > pc) {
        // Something else than code lies in between.
        body.to = before;
        body.open = false;
        return false;
    }
    return !body.left;
}

// Whether `pc` belongs to a function that has its frame on the stack, as is seen from how that begins.
bool Translator::comesAfterFrame(uint64_t pc) {
    constexpr uint64_t FAR = 0x2000;
    constexpr size_t MOST_BODIES = 256;
    for (Body& body : bodies) {
        if (pc < body.from || pc - body.from > body.to - body.from + FAR) continue;
        if (pc <= body.to || (body.open && reaches(body, pc))) return true;
    }
    uint8_t bytes[0x1000];
    for (uint64_t end = pc; end && pc - end < 0x1000;) {
        const uint64_t from = (end - 1) & ~0xFFFull;
        const size_t size = size_t(end - from);
        if (options.read(options.context, from, bytes, size, true) != size) return false;
        for (size_t at = size - 1; at-- > 0;) {
            const uint8_t* b = bytes + at;
            if (options.wide) {
                if ((*b != 0x48 && *b != 0x49) || at + 2 >= size) continue;
                b++;
            }
            if (!(b[0] == 0x8B && b[1] == 0xEC) && !(b[0] == 0x89 && b[1] == 0xE5) && !(b[0] == 0x8D && ((b[1] & 0xF8) == 0x68 || (b[1] & 0xF8) == 0xA8))) continue;
            const uint64_t begins = from + at;
            // If that function was followed before, it ended on the way.
            for (const Body& body : bodies) if (body.from == begins) return false;
            if (!beginsFrame(begins)) continue;
            Body body = {begins, begins, begins, true, false};
            // The first one is what lets the register point there.
            size_t length;
            const uint8_t* const first = read(begins, length, true);
            body.to = decode(first, length, begins, options.wide).next();
            const bool has = reaches(body, pc);
            if (bodies.size() < MOST_BODIES) bodies.push_back(body);
            else bodies[nextBody++ % MOST_BODIES] = body;
            return has;
        }
        end = from;
    }
    return false;
}

// Whether the frame register points to the stack at `pc`, as it mostly does. It does if the function began
// that way, or if the code there comes to put the stack back to where that register points, and does not
// change it before.
bool Translator::hasFrame(uint64_t pc) {
    if (comesAfterFrame(pc)) return true;
    for (const uint64_t place : framePlaces) if (place == pc) return framed;
    framePlaces.clear();
    framed = false;
    constexpr int FAR = 160;
    for (int step = 0; step < FAR; step++) {
        framePlaces.push_back(pc);
        size_t size;
        const uint8_t* const bytes = read(pc, size, true);
        const Instruction i = decode(bytes, size, pc, options.wide);
        const bool fromFrame = (i.op == Op::Mov && i.from.kind == Operand::Register && i.from.reg == 5) ||
            (i.op == Op::Lea && i.address.base == 5 && i.address.index < 0);
        if (i.op == Op::Leave || (fromFrame && i.to.kind == Operand::Register && i.to.reg == 4)) {
            framed = true;
            break;
        }
        if (setsFrame(i) || i.op == Op::Unknown || i.op == Op::Return || i.op == Op::JumpTo) break;
        // Functions leave this register as it was.
        pc = i.op == Op::Jump ? i.target : i.next();
    }
    return framed;
}

// Other threads do not look at the stack, so what is known to lie there needs no order.
bool Translator::isOnStack(const Instruction& i) const {
    const Address& a = i.address;
    // Loops that copy from the stack to elsewhere add the distance between the two to a pointer.
    const bool elsewhere = a.index >= 0 && a.base != 4;
    return a.base >= 0 && !elsewhere && !a.small && onStack >> a.base & 1;
}

// Which registers still point there after an instruction.
void Translator::follow(const Instruction& i) {
    const auto lose = [this](std::initializer_list<int> registers) {
        for (const int r : registers) onStack &= ~(1u << r);
    };
    const bool full = i.size == (options.wide ? 8 : 4);
    bool stays = false;
    switch (i.op) {
        case Op::Mov: stays = full && i.from.kind == Operand::Register && onStack >> i.from.reg & 1; break;
        case Op::Lea: stays = full && isOnStack(i) && i.address.wide == options.wide; break;
        case Op::Alu: stays = full && onStack >> i.to.reg & 1 && (i.from.kind == Operand::Immediate || i.kind == uint8_t(AluOp::Cmp)); break;
        case Op::Inc: case Op::Dec: case Op::Test: stays = full && onStack >> i.to.reg & 1; break;
        case Op::Mul: case Op::ImulWide: case Op::Div: case Op::Idiv: case Op::Widen: case Op::WidenPair: case Op::TimeStamp:
        case Op::CompareExchangePair: lose({0, 2}); break;
        case Op::CpuId: lose({0, 1, 2, 3}); break;
        case Op::Exchange: case Op::ExchangeAdd: if (i.from.kind == Operand::Register) lose({i.from.reg}); break;
        case Op::CompareExchange: case Op::Translate: case Op::Float: lose({0}); break;
        case Op::Loop: lose({1}); break;
        case Op::MoveString: case Op::StoreString: case Op::LoadString: case Op::ScanString: case Op::CompareString:
            lose({0, 1, 6, 7}); break;
        case Op::Vector: case Op::Wide: case Op::ControlRegister: lose({0, 1, 2}); break;
        case Op::Bits: if (i.first >= 0) lose({i.first}); break;
        case Op::PopAll: onStack = 0; break;
        case Op::Leave: lose({5}); break;
        case Op::Call: case Op::CallTo: onStack &= ~CALLED; break;
        default: break;
    }
    if (i.to.kind == Operand::Register || i.to.kind == Operand::High) onStack = stays ? onStack | 1u << i.to.reg : onStack & ~(1u << i.to.reg);
    onStack |= THE_STACK;
}

// Whether a frame begins on the stack where ways meet. That shows by what is done with it later.
uint32_t Translator::frameAt(int index) {
    if (!usesFrame) return 0;
    uint8_t& known = frames[size_t(index)];
    if (!known) known = hasFrame(code[size_t(index)].pc) ? 2 : 1;
    return known == 2 ? THE_FRAME : 0;
}

// The rest of what needs no order, whatever way leads there: this is asked for.
void Translator::findFree() {
    usesFrame = false;
    bases = 0;
    if (!options.strict) return;
    for (const Instruction& i : code) {
        usesFrame |= i.address.base == 5 && i.op != Op::Lea;
        if (i.address.base >= 0) bases |= 1u << i.address.base;
        if (i.op == Op::Mov && i.from.kind == Operand::Register) bases |= 1u << i.from.reg;
    }
    frames.assign(code.size(), 0);
    for (const Run& run : runs) {
        told.assign((run.length + 63) / 64, 0);
        if (options.free) options.free(options.context, run.pc, run.pc + run.length, told.data());
        for (uint32_t n = run.first; n < run.first + run.count; n++) {
            Instruction& i = code[n];
            const uint64_t at = i.pc - run.pc;
            i.free = told[at / 64] >> at % 64 & 1;
            if (i.free) continue;
            const Address& a = i.address;
            const bool fixed = a.base < 0 && a.index < 0 && !a.small;
            // What Windows knows of a thread lies there, and is the business of that thread alone.
            if (fixed && a.segment >= 4) i.free = true;
            else if (fixed && a.offset && a.segment < 0 && options.constant && i.to.kind != Operand::Memory) {
                const uint64_t place = (a.relative ? i.next() : 0) + uint64_t(a.offset);
                i.free = options.constant(options.context, i.pc, a.wide ? place : uint32_t(place));
            }
        }
    }
}

// Instructions after which a single number may go on waiting, since they neither call a helper nor
// go anywhere else.
static bool lets(Op op) {
    switch (op) {
        case Op::Vector: case Op::Wide: case Op::Alu: case Op::Test: case Op::Mov: case Op::MoveZero: case Op::MoveSign: case Op::Lea:
        case Op::Push: case Op::Pop: case Op::Inc: case Op::Dec: case Op::Not: case Op::Neg: case Op::Imul: case Op::Mul:
        case Op::ImulWide: case Op::BitTest: case Op::MoveIf: case Op::SetIf: case Op::Widen: case Op::WidenPair: case Op::Nop:
        case Op::SwapBytes: case Op::SwapMove: case Op::ShiftDouble: case Op::Float: return true;
        default: return false;
    }
}

// ---- All that belongs together ----

int Translator::indexOf(uint64_t pc) const {
    if (kind != Kind::Whole) return pc == start && kind != Kind::Once ? 0 : -1;
    for (size_t at = pc * HASH >> 52;; at = (at + 1) & (slots.size() - 1)) {
        if (!slots[at]) return -1;
        if (code[slots[at] - 1].pc == pc) return slots[at] - 1;
    }
}

void Translator::remember(uint64_t pc, size_t index) {
    size_t at = pc * HASH >> 52;
    while (slots[at]) at = (at + 1) & (slots.size() - 1);
    slots[at] = uint16_t(index + 1);
}

// Reads the program's code from the start on, as far as one stretch goes, or all of it that has run.
void Translator::gather() {
    const bool all = kind == Kind::Whole;
    const size_t most = kind == Kind::Once ? 1 : all ? MOST : LONGEST;
    code.clear();
    runs.clear();
    source.clear();
    if (all) slots.assign(1 << 12, 0);
    todo.assign(1, start);
    for (size_t t = 0; t < todo.size() && code.size() < most; t++) {
        uint64_t at = todo[t];
        if (t && (indexOf(at) >= 0 || !known(knownContext, at))) continue;
        Run run = {at, uint32_t(code.size()), 0, uint32_t(source.size()), 0, Care::None, 0};
        while (code.size() < most && (!run.count || !all || indexOf(at) < 0)) {
            size_t size;
            // What runs only once needs nobody to watch its page. It may be about to write there.
            const bool guess = kind == Kind::Once;
            const uint8_t* bytes = read(at, size, guess);
            Instruction i = decode(bytes, size, at, options.wide);
            // The program is there, and the instruction goes on in a page that did not look like code.
            uint8_t next;
            if (i.op == Op::Unknown && code.empty() && size && size < 15 && options.read(options.context, at + size, &next, 1, false)) {
                (guess ? guessed : piece).size = 0;
                bytes = read(at, size, guess);
                i = decode(bytes, size, at, options.wide);
            }
            // What cannot be read stops the program only once it really gets there.
            if (i.op == Op::Unknown && !code.empty()) break;
            // Runtimes load the address of a function right before they call it.
            if ((i.op == Op::CallTo || i.op == Op::JumpTo) && i.from.kind == Operand::Register && run.count) {
                const Instruction& before = code.back();
                const bool loads = before.op == Op::Mov && before.from.kind == Operand::Immediate && before.to.kind == Operand::Register;
                const uint64_t to = options.wide ? uint64_t(before.immediate) : uint32_t(before.immediate);
                if (loads && before.size == (options.wide ? 8 : 4) && before.to.reg == i.from.reg && !(to >> 47)) {
                    i.op = i.op == Op::CallTo ? Op::Call : Op::Jump;
                    i.target = to;
                }
            }
            if (all) remember(at, code.size());
            code.push_back(i);
            run.count++;
            // If it is not known, a change to any of what is there may make it so.
            const size_t used = i.op == Op::Unknown ? size : i.length;
            source.insert(source.end(), bytes, bytes + used);
            run.length += uint32_t(used);
            at = i.next();
            const bool jumps = i.op == Op::JumpIf || i.op == Op::Loop || i.op == Op::JumpIfZeroCount || i.op == Op::Jump;
            if (all && jumps) todo.push_back(i.target);
            if (!i.endsBlock()) continue;
            // What comes after a call belongs to this as well, if the program ever got there.
            const bool calls = i.op == Op::Call || i.op == Op::CallTo;
            if (!all || !calls || !known(knownContext, at)) break;
        }
        if (!run.count) continue;
        // What is done only once is not kept, and what cannot be read leaves nothing to look at.
        if (kind != Kind::Once && run.length) run.care = careOf(run.pc, run.length);
        run.sum = sumOf(source.data() + run.source, run.length);
        // Of what lies in a second page nobody would have heard until now.
        const bool twoPages = run.length && (run.pc ^ (run.pc + run.length - 1)) >> 12;
        if (kind != Kind::Once && options.care && twoPages && !isSame(run)) run.care = Care::Loose;
        runs.push_back(run);
    }

    singly = 0;
    for (const Instruction& i : code) {
        if (i.op == Op::Vector && i.to.kind == Operand::Vector && !(i.code & (M38 | M3A)) && (i.code & PF2) >= PF3) singly |= uint16_t(1 << i.to.reg);
    }
    next.assign(code.size(), -1);
    target.assign(code.size(), -1);
    seen.assign(code.size(), -1);
    meets.assign(code.size(), 0);
    meets[0] = 1;
    for (const Run& run : runs) {
        for (uint32_t n = run.first; n < run.first + run.count; n++) {
            const Instruction& i = code[n];
            if (i.op == Op::JumpIf || i.op == Op::Loop || i.op == Op::JumpIfZeroCount || i.op == Op::Jump) {
                seen[n] = target[n] = indexOf(i.target);
                // Within a stretch it is known what comes further on, though jumps there leave it.
                if (!all && i.target > i.pc) {
                    for (size_t m = n + 1; m < code.size() && code[m].pc <= i.target; m++) if (code[m].pc == i.target) seen[n] = int32_t(m);
                }
            }
            if (target[n] >= 0) meets[size_t(target[n])] = 1;
            if (n + 1 < run.first + run.count) {
                next[n] = int32_t(n + 1);
            } else if (all && (!i.endsBlock() || i.op == Op::Call || i.op == Op::CallTo)) {
                next[n] = indexOf(i.next());
                if (next[n] >= 0) meets[size_t(next[n])] = 1;
            }
        }
    }
}

// Whether translating all of that together brings anything: that is if one part of it leads to another.
bool Translator::isWorthIt() const {
    if (always) return true;
    for (size_t n = 0; n < code.size(); n++) if (target[n] >= 0 || (next[n] >= 0 && code[n].endsBlock())) return true;
    return false;
}

// Finds out for each instruction which of the flags somebody asks for after it.
void Translator::findNeeds() {
    // Of these two nobody asks long after work on whole numbers, across a call or a return least of all.
    // Comparisons of fractions are another matter: they tell more in them, and helpers of compilers
    // pass that on.
    constexpr uint8_t RARE = PF | AF;
    const auto leaves = [](Op op) { return op == Op::Call || op == Op::CallTo || op == Op::JumpTo || op == Op::Return; };
    const auto add = [](Need& to, uint16_t there) {
        to.sure |= uint8_t(there) | uint8_t(there >> 8 & ~RARE);
        to.rare |= uint8_t(there >> 8 & RARE);
    };
    const size_t count = code.size();
    outside.assign(count, {});
    needs.assign(count, {});
    live.assign(count, 0);
    silent.assign(count, 0);
    // Where only one stretch is written, even its own start is looked at like any other place before.
    const bool all = kind == Kind::Whole;
    const auto within = [&](size_t n) { return seen[n] >= 0 && (all || size_t(seen[n]) > n); };
    for (size_t n = 0; n < count; n++) {
        const Instruction& i = code[n];
        const bool branches = i.op == Op::JumpIf || i.op == Op::Loop || i.op == Op::JumpIfZeroCount;
        if ((branches || i.op == Op::Jump) && !within(n)) add(outside[n], wantedAt(i.target));
        if (i.op == Op::Jump) continue;
        if (i.op == Op::Call) add(outside[n], uint16_t((wantedAt(i.target) & ~(RARE | RARE << 8)) | RARE << 8));
        else if (leaves(i.op)) add(outside[n], ALL_FLAGS << 8);
        else if (i.endsBlock()) outside[n].sure = ALL_FLAGS;
        else if (next[n] < 0) add(outside[n], wantedAt(i.next()));
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t n = count; n-- > 0;) {
            const Instruction& i = code[n];
            Need after = outside[n];
            const auto merge = [&](int32_t to) {
                after.sure |= needs[size_t(to)].sure;
                after.rare |= needs[size_t(to)].rare;
            };
            if (within(n)) merge(seen[n]);
            if (next[n] >= 0 && !i.endsBlock()) merge(next[n]);
            const bool fractions = i.op == Op::Vector || i.op == Op::Wide || i.op == Op::Float || i.op == Op::StoreAh || i.op == Op::PopFlags;
            live[n] = fractions ? after.sure | after.rare : after.sure;
            if (!i.maybe) {
                after.sure &= uint8_t(~(i.writes | i.vague));
                after.rare &= uint8_t(~(i.writes | i.vague));
            }
            after.sure |= i.reads;
            if (needs[n] == after) continue;
            needs[n] = after;
            changed = all;
        }
    }
    // What moving the stack leaves in the flags before a call or a return means nothing at all.
    for (size_t n = 1; n < count; n++) {
        if (!leaves(code[n].op)) continue;
        for (size_t m = n; m-- > 0 && next[m] == int32_t(m + 1) && !meets[m + 1];) {
            const Instruction& i = code[m];
            if (i.endsBlock() || i.op == Op::JumpIf || i.op == Op::Loop || i.op == Op::JumpIfZeroCount) break;
            if (!(i.writes | i.vague | i.reads)) continue;
            const bool moves = i.op == Op::Alu && i.from.kind == Operand::Immediate && i.to.kind == Operand::Register && i.to.reg == 4;
            if (!moves || i.kind == uint8_t(AluOp::Cmp)) break;
            live[m] = 0;
            silent[n] = 1;
            break;
        }
    }
}

void Translator::turn(bool toCold) {
    if (cold == toCold) return;
    cold = toCold;
    std::swap(this->Assembler::code, otherCode);
    std::swap(limit, otherLimit);
}

// Writes what comes one after the other from some place on, until that leads out or to code that is there already.
void Translator::trace(Entry& first) {
    const bool all = kind == Kind::Whole;
    flowAs(first.flow);
    carry = Carry::Subtracted;
    const auto enter = [this](Entry& e) {
        // No two of them share their first word.
        if (this->Assembler::code == firstWord) nothing();
        bind(e.label);
        firstWord = e.word = this->Assembler::code;
        e.written = true;
    };
    if (!first.written) enter(first);
    bool entered = true;
    for (size_t at = first.index; !full;) {
        if (meets[at] && !entered) {
            if (needs[at].sure & CF) carryAsAfter(Carry::Subtracted);
            carry = Carry::Subtracted;
            Entry& e = arrive(int(at));
            if (e.written) return b(e.label);
            flowAs(e.flow);
            enter(e);
        }
        entered = false;
        const Instruction& i = code[at];
        const bool ends = i.endsBlock(), jumps = i.op == Op::Jump || i.op == Op::JumpIf || i.op == Op::Loop || i.op == Op::JumpIfZeroCount;
        // A jump to something that belongs here needs nothing but that this comes next.
        if (all && i.op == Op::Jump && target[at] >= 0) {
            at = size_t(target[at]);
            continue;
        }
        if (!lets(i.op) && !(all && jumps)) settleAll();
        wanted = live[at];
        flagsLeave = !silent[at];
        mark(i.pc);
        // Jumps are changed when it is known where they go. The first word of an entry must stay as it is,
        // for it makes way for one that leads out.
        if (jumps && this->Assembler::code == firstWord) nothing();
        if (all && i.op == Op::JumpIf && target[at] >= 0 && i.target < i.pc) {
            // Back to the start of a loop, which comes right here if it is not there yet for what is known
            // by now. Elsewhere it would have to jump back and forth each time round.
            const Entry* const e = entryFor(target[at]);
            if (e && !e->written) {
                branchIf(i, true, i.next());
                at = size_t(target[at]);
                continue;
            }
        }
        wrote = false;
        goesOn = all && next[at] >= 0;
        left = 16;
        // This counts before it jumps.
        if (i.op == Op::Loop) follow(i);
        write(i);
        follow(i);
        if (i.op == Op::Vector || i.op == Op::Wide || i.op == Op::Float) loose = true;
        if ((i.op == Op::Vector || i.op == Op::Wide) && i.to.kind == Operand::Vector) used[i.to.reg] = left;
        if (i.op == Op::RestoreFloat) useAll();
        if (ends && !goesOn) return;
        if (ends) {
            // Whoever comes back from the call may have been away for long. Nobody else may come in here,
            // for they would come without what the call leaves behind.
            if (this->Assembler::code == firstWord) nothing();
            Entry& e = entries.add();
            e = {uint32_t(next[at]), flowNow(), {}, this->Assembler::code, true};
            e.flow.top |= 8;
            firstWord = e.word;
        }
        const uint64_t after = i.next();
        if (wrote && next[at] >= 0) {
            settleAll();
            // If that went into this very stretch, the rest of it may be new.
            ldr(3, BRIEF, STATE, FIELD(written));
            movImm(PLACE, start);
            sub(true, BRIEF, BRIEF, PLACE);
            lsr(true, BRIEF, BRIEF, 10);
            cbz(true, BRIEF, atEnd([this, after] {
                carryAsAfter(Carry::Subtracted);
                storeTop();
                movImm(PLACE, after);
                jump(shared.lookup);
            }));
        }
        if (next[at] < 0) return go(after);
        at = size_t(next[at]);
    }
}

// The ways out for the case that the program's code is not the same any more.
void Translator::writeGates() {
    for (size_t n = 0; n < entries.size() && !full; n++) {
        const Entry& e = entries[n];
        const uint64_t pc = code[e.index].pc;
        gates.push_back({e.word, this->Assembler::code, 0});
        flowAs(e.flow);
        top &= 7;
        carry = Carry::Subtracted;
        mark(pc);
        settleAll();
        storeTop();
        movImm(PLACE, pc);
        jump(shared.again);
    }
}

bool Translator::translate(uint64_t asked, Kind as) {
    // What looks after itself may have changed since, and nobody tells of what is translated together.
    if (as == Kind::Whole || (!runs.empty() && isLoose())) forget();
    key = asked;
    kind = as;
    start = current = key & ((1ull << TOP_AT) - 1);
    startTop = int(key >> TOP_AT);
    piece.size = piece.asked = guessed.size = guessed.asked = 0;
    first = aside = nullptr;
    counted = full = false;
    gather();
    if (kind == Kind::Whole) {
        for (const Run& run : runs) if (run.care == Care::Loose || !run.length) return false;
        if (!isWorthIt()) return false;
    }
    findNeeds();
    findFree();

    uses.clear();
    late.clear();
    ways.clear();
    entries.clear();
    sites.clear();
    gates.clear();
    for (const int side : {0, 1}) {
        marks[side].clear();
        parts[side].clear();
    }
    uint32_t* const startCode = this->Assembler::code = ground.hot;
    limit = ground.hotEnd;
    otherCode = ground.cold;
    otherLimit = ground.coldEnd;
    begin[0] = ground.hot;
    begin[1] = ground.cold;
    cold = false;
    firstWord = nullptr;
    for (int& w : waiting) w = -1;
    top = startTop;
    cleared = 0;
    onStack = THE_STACK;
    useAll();
    carry = Carry::Subtracted;

    // Whoever comes from outside comes in here, and knows of nothing but the stack itself.
    Entry& entry = entries.add();
    entry = {0, flowAt(0), {}, startCode, kind != Kind::Whole};
    if (kind != Kind::Whole) {
        counted = kind == Kind::Counted && !isLoose();
        turn(true);
        mark(start);
        aside = this->Assembler::code;
        if (counted) {
            call(shared.count);
            put(uint32_t(key));
            put(uint32_t(key >> 32));
            jump(startCode + 1);
        }
        if (runs.front().care != Care::None) wayAgain();
        turn(false);
        mark(start);
        bind(entry.label);
        firstWord = startCode;
        if (counted) jump(aside);
        if (isLoose()) lookAtItself();
    }
    for (size_t e = 0, l = 0; !full && (e < entries.size() || l < late.size());) {
        for (; e < entries.size(); e++) if (!entries[e].written || !e) trace(entries[e]);
        turn(true);
        for (; l < late.size() && !full; l++) {
            Late& one = late[l];
            bind(one.from);
            carry = one.carry;
            flowAs(one.flow);
            mark(one.pc);
            const uint32_t* const at = this->Assembler::code;
            const size_t before = sites.size();
            one.write();
            // Where that is nothing but a way out, the branch can go there by itself.
            if (one.from.count == 1 && sites.size() > before && sites[before].at == at) sites[before].branch = uses[size_t(one.from.last)].at;
        }
        if (e == entries.size() && l == late.size() && kind == Kind::Whole) writeGates();
        turn(false);
    }
    if (full) return false;
    instructions += code.size();
    end[0] = ground.hot = this->Assembler::code;
    end[1] = ground.cold = otherCode;
    first = startCode;
    return true;
}

// ---- What every stretch shares ----

Enter Translator::writeShared(Assembler& a, Shared& shared, bool wide, int often) {
    const auto save = [&] {
        for (int r = 0; r < 16; r += 2) a.stp(HOST[r], HOST[r + 1], STATE, FIELD(gpr) + 8 * r);
        a.stp(PARITY, ADJUST, STATE, FIELD(parity));
        a.str(3, RETURNS, STATE, FIELD(returns));
        a.readFlags(T0);
        a.str(2, T0, STATE, FIELD(nzcv));
        for (int v = 0; v < 16; v += 2) a.stpQ(v, v + 1, STATE, FIELD(vector) + 16 * v);
        for (int v = 0; v < 8; v++) a.strV(3, MEDIA + v, STATE, FIELD(media) + 8 * v);
    };
    const auto restore = [&] {
        for (int v = 0; v < 16; v += 2) a.ldpQ(v, v + 1, STATE, FIELD(vector) + 16 * v);
        for (int v = 0; v < 8; v++) a.ldrV(3, MEDIA + v, STATE, FIELD(media) + 8 * v);
        a.ldr(3, T0, STATE, FIELD(rounding));
        a.writeRounding(T0);
        a.ldr(2, T0, STATE, FIELD(nzcv));
        a.writeFlags(T0);
        a.ldp(PARITY, ADJUST, STATE, FIELD(parity));
        a.ldr(3, RETURNS, STATE, FIELD(returns));
        for (int r = 0; r < 16; r += 2) a.ldp(HOST[r], HOST[r + 1], STATE, FIELD(gpr) + 8 * r);
    };
    constexpr int FRAME_SIZE = ENTRY_FRAME;

    const auto enter = reinterpret_cast<Enter>(a.code);
    a.addSubImm(true, true, false, SP, SP, FRAME_SIZE);
    for (int r = 0; r < 12; r += 2) a.stp(19 + r, 20 + r, SP, 8 * r);
    for (int v = 0; v < 8; v += 2) a.stpD(8 + v, 9 + v, SP, 96 + 8 * v);
    a.mov(true, STATE, 0);
    a.addSubImm(true, false, false, T0, SP, 0);
    a.str(3, T0, STATE, FIELD(frame));
    Label elsewhere;
    a.ldr(3, T0, STATE, FIELD(wanted));
    a.cbnz(true, T0, elsewhere);
    a.mov(true, BRIEF, 1);
    restore();
    a.br(BRIEF);

    shared.stop = a.code;
    a.str(3, PLACE, STATE, FIELD(pc));
    a.str(2, BRIEF, STATE, FIELD(stop));
    save();
    shared.saved = a.code;
    for (int v = 0; v < 8; v += 2) a.ldpD(8 + v, 9 + v, SP, 96 + 8 * v);
    for (int r = 0; r < 12; r += 2) a.ldp(19 + r, 20 + r, SP, 8 * r);
    a.addSubImm(true, false, false, SP, SP, FRAME_SIZE);
    a.writeRounding(ZR);
    a.ret();
    // The thread has to go on from another place, and the state is not to be saved over.
    a.bind(elsewhere);
    a.movImm(BRIEF, uint32_t(Stop::Lookup));
    a.str(2, BRIEF, STATE, FIELD(stop));
    a.jump(shared.saved);
    shared.left = a.code;

    if (often >= 0) {
        shared.enough = a.code;
        a.ldr(3, PLACE, LINK);
        a.ubfx(true, BRIEF, PLACE, TOP_AT, 3);
        a.str(2, BRIEF, STATE, FIELD(top));
        a.ubfx(true, PLACE, PLACE, 0, TOP_AT);
        a.movImm(BRIEF, uint32_t(Stop::Often));
        a.jump(shared.stop);
        // One more run of a stretch. After so many this leaves, and starts anew.
        shared.count = a.code;
        Label more;
        a.ldr(3, PLACE, LINK);
        a.movImm(T0, uint64_t(shared.counters));
        a.eor(true, T1, PLACE, PLACE, LSR, Shared::COUNTERS);
        a.ubfx(true, T1, T1, 0, Shared::COUNTERS);
        a.add(true, T0, T0, T1, LSL, 2);
        a.ldr(2, T1, T0);
        a.addSubImm(false, false, false, T1, T1, 1);
        a.tbz(T1, often, more);
        a.str(2, ZR, T0);
        a.jump(shared.enough);
        a.bind(more);
        a.str(2, T1, T0);
        a.addSubImm(true, false, false, LINK, LINK, 8);
        a.ret();
    }

    shared.link = a.code;
    a.ldr(3, PLACE, LINK);
    a.str(3, LINK, STATE, FIELD(link));
    a.ubfx(true, BRIEF, PLACE, TOP_AT, 3);
    a.str(2, BRIEF, STATE, FIELD(top));
    a.ubfx(true, PLACE, PLACE, 0, TOP_AT);
    a.movImm(BRIEF, uint32_t(Stop::Link));
    a.jump(shared.stop);

    shared.again = a.code;
    a.movImm(BRIEF, uint32_t(Stop::Again));
    a.jump(shared.stop);

    // Each thread remembers only some places. Mostly the list of all has the others.
    shared.lookup = a.code;
    Label away;
    a.ldr(2, T0, STATE, FIELD(top));
    a.cbnz(false, T0, away);
    a.movImm(T0, uint64_t(shared.list));
    a.ldr(3, T0, T0);
    a.movImm(T1, HASH);
    a.mul(true, T1, PLACE, T1);
    a.ldr(3, T2, T0);
    a.shiftBy(true, LSR, T1, T1, T2);
    a.add(true, T0, T0, T1, LSL, 4);
    Label found, gone;
    for (int n = 0; n < NEARBY; n++) {
        a.addSubImm(true, false, false, T0, T0, 16);
        a.ldp(T1, T2, T0, 0);
        a.sub(true, T1, T1, PLACE);
        a.cbz(true, T1, found);
    }
    a.b(away);
    a.bind(found);
    a.cbz(true, T2, away);
    // The next time this thread finds it at once. Who drops a stretch takes it from the list first
    // and from the tables of the threads then, so once written down it has to be in the list still.
    a.ldr(3, BRIEF, STATE, FIELD(table));
    a.eor(true, T1, PLACE, PLACE, LSR, TABLE_FOLD);
    a.ubfx(true, T1, T1, 0, TABLE_BITS);
    a.add(true, BRIEF, BRIEF, T1, LSL, 4);
    a.str(3, T2, BRIEF, 8);
    a.stlr(3, PLACE, BRIEF);
    a.barrier();
    a.ldr(3, T1, T0, 8);
    a.sub(true, T1, T1, T2);
    a.cbnz(true, T1, gone);
    a.br(T2);
    a.bind(gone);
    a.movImm(T1, ~0ull);
    a.str(3, T1, BRIEF);
    a.bind(away);
    a.movImm(BRIEF, uint32_t(Stop::Lookup));
    a.jump(shared.stop);

    // The call may be noted down a little further up, if others in between never came back, or it was
    // from code that leaves the top of the x87 stack elsewhere. Otherwise this is no return, or it is one
    // to code that is not x86, and what is noted down stays as it was.
    shared.missed = a.code;
    Label next, noted, search;
    a.addSubImm(true, true, false, T2, RETURNS, 16);
    a.movImm(T4, 5);
    a.bind(next);
    a.ldpPost(T0, LINK, T2, 16);
    a.eor(true, T0, T0, PLACE);
    a.logicImm(true, 2, T0, T0, shared.tag);
    a.lsl(true, T1, T0, 64 - TOP_AT);
    a.cbz(true, T1, noted);
    a.addSubImm(false, true, false, T4, T4, 1);
    a.cbnz(false, T4, next);
    a.addSubImm(true, true, false, RETURNS, RETURNS, 16);
    a.b(search);
    a.bind(noted);
    a.mov(true, RETURNS, T2);
    a.cbnz(true, T0, search);
    a.ret();
    a.bind(search);
    if (!wide) a.orr(true, PLACE, PLACE, T3, LSL, TOP_AT);
    Label strange;
    a.ldr(3, BRIEF, STATE, FIELD(table));
    a.eor(true, T0, PLACE, PLACE, LSR, TABLE_FOLD);
    a.ubfx(true, T0, T0, 0, TABLE_BITS);
    a.add(true, BRIEF, BRIEF, T0, LSL, 4);
    a.ldp(T0, T1, BRIEF, 0);
    a.sub(true, T0, T0, PLACE);
    a.cbnz(true, T0, strange);
    a.br(T1);
    a.bind(strange);
    a.ubfx(true, T0, PLACE, TOP_AT, 3);
    a.str(2, T0, STATE, FIELD(top));
    a.ubfx(true, PLACE, PLACE, 0, TOP_AT);
    a.jump(shared.lookup);

    shared.help = a.code;
    a.str(3, 30, STATE, FIELD(link));
    a.str(3, PLACE, STATE, FIELD(address));
    save();
    shared.helped = a.code;
    a.str(3, 30, STATE, FIELD(helping));
    a.writeRounding(ZR);
    a.mov(true, 0, STATE);
    a.mov(false, 1, T6);
    a.blr(T5);
    a.str(3, ZR, STATE, FIELD(helping));
    Label stays;
    a.ldr(3, T0, STATE, FIELD(wanted));
    a.cbz(true, T0, stays);
    a.jump(elsewhere.at);
    a.bind(stays);
    restore();
    a.ldr(3, PLACE, STATE, FIELD(address));
    a.ldr(3, 30, STATE, FIELD(link));
    a.ret();
    shared.end = a.code;
    return enter;
}

}  // namespace cpu
