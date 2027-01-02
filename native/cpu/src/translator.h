// Turns x86 code into ARM code: one stretch at a time, or for code that runs often all that belongs together.
#pragma once
#include <type_traits>
#include <vector>

#include "a64.h"
#include "cpu.h"
#include "spare.h"
#include "x86.h"

namespace cpu {

// Code that every stretch of one room shares, and what it needs.
struct Shared {
    const uint32_t* link = nullptr;    // leaves to connect a jump with where it goes: the key of that lies behind the call
    const uint32_t* again = nullptr;   // leaves for another look at the program's code
    const uint32_t* lookup = nullptr;  // leaves to find where register TARGET points
    const uint32_t* stop = nullptr;    // leaves with a reason
    const uint32_t* help = nullptr;    // calls a function and comes back
    const uint32_t* missed = nullptr;  // returns to PLACE, which is not the return address noted down last
    const uint32_t* count = nullptr;   // counts one more run of the stretch whose key lies behind the call
    const uint32_t* enough = nullptr;  // leaves since that ran often enough
    // The program's registers are in their places, but for three parts of this: the way in from the start to
    // `stop`, from `saved` to `left`, and from `helped` to the end. There the state has them.
    const uint32_t *saved = nullptr, *left = nullptr, *helped = nullptr, *end = nullptr;
    // Changes some of the highest bits of the return addresses that are noted down, in each room for
    // code others. So nobody goes from one room back to another, which may be gone by then.
    uint64_t tag = 0;
    // The list of all stretches, for `lookup` to look into before it leaves.
    const uint64_t* const* list = nullptr;
    // How often stretches ran. Several may share one of these numbers.
    uint32_t* counters = nullptr;
    static constexpr int COUNTERS = 12;  // as a power of two
    static uint32_t counterOf(uint64_t key) { return uint32_t(key ^ key >> COUNTERS) & ((1u << COUNTERS) - 1); }
};
// The way in from outside.
using Enter = void (*)(State*, const void*);

struct TableEntry {
    uint64_t pc;
    const void* code;
};

// The list starts with how far a key times HASH is shifted down for its place, and has its entries
// from the third word on. Whatever is not in its place is in one of those behind it.
constexpr uint64_t HASH = 0x9E3779B97F4A7C15;
constexpr int NEARBY = 4;  // so many `lookup` tries

// A way out of a stretch to another, whose place in memory is known when that is. Until then it is a
// call of `link`, and either way the key of that stretch lies behind it.
struct Site {
    uint32_t* at;
    uint32_t* branch;  // the one that leads only here, if it can go straight too
    bool returns;      // to where the program was before, as loops do, or to a function
};

// From this word on, the code belongs to the instruction at `pc`.
struct Mark {
    uint64_t word : 16, pc : 10;  // from the start of the part
    uint64_t top : 3;             // of the x87 stack
    uint64_t added : 1;           // the carry is not the other way round
    uint64_t waiting : 24;        // of each waiting place, whose it is, whether it is double, and whether it is used
};
// A part of the code with its marks, which count from where it starts, here and in the program.
struct Part {
    const uint32_t* from;
    uint64_t pc;
    uint32_t firstMark;
};
// Some of the program's code that goes on without a gap.
struct Run {
    uint64_t pc;
    uint32_t first, count;     // instructions
    uint32_t source, length;   // bytes
    Care care;
    uint64_t sum;  // of the bytes
};
// A place in code that was translated together where threads come by before long, whatever they do.
// Once each of these words leads out, nobody stays in there.
struct Gate {
    uint32_t *word, *way;
    uint32_t kept;  // the word while it leads out
};

// What came of a translation. The first of two is the hot side each time, and the second the cold one.
struct Written {
    uint64_t key = 0;
    uint32_t* first = nullptr;  // where it is entered, or nothing if nothing came of it
    // The first word of a stretch may have to lead elsewhere. This is where, on the cold side: first
    // the way to count one more run, for those that are counted, and then for those whose code may
    // change a place for the first word itself, a sum of the program's code, and the way to look at that.
    uint32_t* aside = nullptr;
    static constexpr uint32_t COUNTING = 4, WAY_AGAIN = 3;
    bool counted = false;
    uint32_t *begin[2] = {}, *end[2] = {};  // all that was written
    std::vector<Mark> marks[2];
    std::vector<Part> parts[2];
    std::vector<Site> sites;
    std::vector<Run> runs;  // the first is where it starts
    std::vector<Gate> gates;
};

// Where code goes. What mostly runs lies close together, and what is seldom needed elsewhere, though
// not too far for a branch on a condition.
struct Ground {
    uint32_t *hot = nullptr, *hotEnd = nullptr, *cold = nullptr, *coldEnd = nullptr;
};

class Translator : public Assembler, public Written {
public:
    explicit Translator(const Options& options) : options(options) {}
    static constexpr int LONGEST = 64;   // instructions in one stretch
    static constexpr size_t MOST = 600;  // in all that is translated together

    // What is translated is named by its address together with the top of the x87 stack.
    static constexpr int TOP_AT = 60;
    static uint64_t keyOf(uint64_t pc, uint32_t top) { return pc | uint64_t(top) << TOP_AT; }

    enum class Kind : uint8_t {
        Once,     // a single instruction, not to be kept
        Stretch,  // up to the first jump that is always taken
        Counted,  // the same, with a first word that leads to `count`
        Whole,    // with all that can be reached from there and has run before
    };
    // False if there was no place, which `full` tells, or if it is not worth it to translate that together.
    bool translate(uint64_t key, Kind kind);
    uint64_t instructions = 0;
    Shared shared;
    Ground ground;
    // Tells which places have run before.
    bool (*known)(const void* context, uint64_t pc) = nullptr;
    const void* knownContext = nullptr;
    // For tests: whatever it is, it is worth it.
    bool always = false;
    // Some of the program's code changed.
    void forget() {
        framePlaces.clear();
        bodies.clear();
    }
    // Whether the program's code is still what it was, and needs the same care.
    bool isSame(const Run& run) const;
    // Writes what is shared, and gives back the way in, which threads may use at any moment: it is
    // for the caller to announce it, once all of this can be run.
    static Enter writeShared(Assembler& a, Shared& shared, bool wide, int often);

private:
    enum class Carry { Subtracted, Added };
    struct Second {
        bool constant;
        int64_t value;
        Reg reg;
    };
    struct Place {
        Reg base;
        int32_t offset;
    };
    // What is known while code is written, and has to be the same where two ways meet.
    struct Flow {
        int top = 0;
        int8_t waiting[16];
        uint8_t size[16];
        uint8_t used[16];
        uint32_t cleared = 0;
        uint32_t stack = 0;  // of the registers that addresses are made from, those that surely point to the stack
    };
    // Code that is written on the cold side.
    struct Late {
        Label from;
        Carry carry;
        uint64_t pc;
        Flow flow;
        Action write;
    };
    // An instruction that jumps lead to, with what is known there. There may be several of the same.
    struct Entry {
        uint32_t index;
        Flow flow;
        Label label;
        uint32_t* word;
        bool written;
    };
    // What code still wants of the flags, and of the rare ones among them that nobody was seen to ask for.
    struct Need {
        uint8_t sure = 0, rare = 0;
        bool operator==(const Need&) const = default;
    };

    const Options& options;
    Kind kind = Kind::Once;
    std::vector<Instruction> code;
    // Of each instruction: the ones that may come after it, or -1 if they are not among these.
    std::vector<int32_t> next, target;
    std::vector<int32_t> seen;    // where a jump leads, even if nobody can go straight there
    std::vector<uint8_t> live;    // flags that somebody looks at after each instruction
    std::vector<uint8_t> meets;   // other ways lead there too
    std::vector<uint8_t> silent;  // of calls and returns: nobody asks for what is in the flags by then
    std::vector<Need> needs, outside;
    std::vector<uint64_t> todo;
    std::vector<uint64_t> told;
    std::vector<uint8_t> frames;  // whether a frame begins there, or 0 where that was not asked yet
    uint16_t singly = 0;          // vector registers that single numbers are put into, one bit each
    uint32_t bases = 0;           // registers that addresses are made from, one bit each
    bool usesFrame = false;
    std::vector<uint8_t> source;  // the program's code as it was read
    std::vector<uint16_t> slots;  // finds an instruction by its address
    Pool<Late> late;
    Pool<Label> ways;
    Pool<Entry> entries;
    uint64_t start = 0;
    bool cold = false;
    uint32_t *otherCode = nullptr, *otherLimit = nullptr;  // of the side that is not written to
    const uint32_t* firstWord = nullptr;  // of the last entry
    // Some load came that nothing holds back from what is stored later.
    bool loose = true;
    Carry carry = Carry::Subtracted;
    bool wrote = false;
    uint64_t current = 0;  // the instruction being written
    uint8_t wanted = 0;  // the entry of `live` for the instruction being written
    bool flagsLeave = true;  // whoever comes after a call or return may look at the flags
    bool goesOn = false;     // what comes after a call is written right behind it
    // Where hasFrame has been, and what it found there.
    std::vector<uint64_t> framePlaces;
    bool framed = false;
    // Part of a function with a frame on the stack, as far as it was followed from where that begins.
    struct Body {
        uint64_t from, to, reach;  // jumps so far lead up to there
        bool open;                 // it may go on behind that
        bool left;                 // the register has been given back, and only the return is missing
    };
    std::vector<Body> bodies;
    size_t nextBody = 0;

    // The program's code is asked for in larger pieces, since asking takes longer than reading.
    struct Piece {
        uint8_t bytes[512];
        uint64_t from = 0;
        size_t size = 0, asked = 0;
    };
    mutable Piece piece, guessed;

    // Up to 15 bytes, as many as an instruction can have.
    const uint8_t* read(uint64_t pc, size_t& size, bool guess = false) const;
    Care careOf(uint64_t pc, size_t length) const;
    static uint64_t sumOf(const uint8_t* bytes, size_t size);
    bool isLoose() const { return runs.front().care == Care::Loose; }
    bool isWorthIt() const;
    void wayAgain();
    void lookAtItself();
    uint16_t wantedAt(uint64_t pc) const;
    bool wants(uint8_t flags) const { return wanted & flags; }

    void gather();
    int indexOf(uint64_t pc) const;
    void remember(uint64_t pc, size_t index);
    void findNeeds();
    void turn(bool toCold);
    void trace(Entry& first);
    void writeGates();
    void mark(uint64_t pc);
    void write(const Instruction& i);

    // Where execution goes on.
    Flow flowNow() const;
    void flowAs(const Flow& flow);
    Entry* entryFor(int index);
    Entry& arrive(int index);
    static bool fits(const Flow& here, const Flow& there);
    bool loses(const Flow& here, const Flow& there) const;
    int loss(const Flow& here, const Flow& there) const;
    static Entry& widen(Entry& e, const Flow& now);
    Flow flowAt(int index);
    void conform(const Flow& flow);
    bool wantsCarryAt(uint64_t pc) const;
    Label& wayTo(uint64_t target);
    void branchIf(const Instruction& i, bool turned, uint64_t to);
    void go(uint64_t target);
    void goTo(Reg target, bool calls = false);
    void noteCall(uint64_t next, Label& back);
    void comeBack(uint64_t next);
    void callTo(uint64_t target, uint64_t next);
    void goBack();
    void addTop();
    void leave(Stop reason, uint64_t pc);
    // A place for what is written on the cold side to come back to.
    Label* wayBack() { return &ways.add(); }
    Label& atEnd(const Action& write);
    void ifBit(bool isSet, Reg reg, int bit, Label& to);
    void help(void (*function)(State*, uint32_t), uint32_t argument);

    // Flags.
    void carryAsAfter(Carry form);
    Cond condition(int x86);
    void oddParity(Reg to);
    void flagsOf(Reg result, int size, Reg carryBit = ZR, Reg overflowBit = ZR);
    void changeFlags(Reg carryBit, Reg overflowBit = -1);
    void changeZero(Reg zeroBit);

    // Operands.
    void constantAdd(bool x, bool sub, bool flags, Reg d, Reg n, int64_t value, Reg spare);
    Place place(const Instruction& i, int size);
    Reg wholePlace(const Instruction& i);
    Reg wholePlace(const Place& at);
    bool ordered(const Instruction& i) const;
    bool needsWhole(const Instruction& i) const;
    void load(int size, Reg to, Place from, bool ordered);
    void store(int size, Reg from, Place to, bool ordered);
    Reg get(const Instruction& i, const Operand& o, int size, Reg spare, Place& at);
    Reg extended(Reg from, int size, bool isSigned, Reg to);
    void set(const Instruction& i, const Operand& o, int size, Reg value, const Place& at);
    Second second(const Instruction& i, int size, Reg spare, Place& at);
    Reg inRegister(const Second& s, int size, Reg spare);

    // Vectors. A single number that was worked out waits in a register of its own, since x86 keeps
    // the rest of the register around it and mostly nobody ever looks at that.
    void settle(int reg);
    void settleAll();
    int whole(int reg);                      // the register with all of it in place
    int lowOf(int reg, int size);            // a register whose lowest number is right
    int newLow(int reg, int size, int keep = -1);  // where to put a new lowest number
    void forgetLow(int reg);                 // the whole register is about to be written
    int from(const Instruction& i, int size, int spare);
    // Where it is known that nothing but zeros lies beyond a number, no number has to wait: whatever the
    // processor writes there clears the rest of the register by itself. This is how many bytes may be
    // something else, and `left` the same for the register that is being written.
    uint8_t used[32], left = 16;
    int usedOf(const Operand& o) const { return o.kind == Operand::Vector ? used[o.reg] : 16; }
    void useAll() { for (uint8_t& u : used) u = 16; }
    void lowTo(int to, int from, int size);  // moves a single number to where newLow said
    void vector(const Instruction& i);
    void singles(const Instruction& i);
    void compareSingles(bool wide, int a, int b);
    void vectorCompare(const Instruction& i);
    void vectorShift(const Instruction& i);
    void toWhole(Reg to, int from, bool wide, int size);
    void toWholes(int to, int from);
    void doublesToWholes(int to, int from);
    void shuffle(int log, int to, int from, int places, int spare);
    void shuffleTwo(int to, int from, int places);
    void vectorHelp(const Instruction& i);
    void testFlags(int same, int other);
    static uint32_t oneForOne(int code);

    // AVX. The upper halves of its registers are kept in the state, and those of `cleared` are
    // known to be nothing.
    uint32_t cleared = 0;
    int upperOf(int reg, int spare);
    void setUpper(int reg, int from);
    void clearUpper(int reg);
    void clearUppers();
    void become(int reg, int from);
    void lanes(const Instruction& i);
    void fusedVector(const Instruction& i);
    void compareAs(int to, int a, int b, bool wide, int kind);
    void placesOfBytes(int times, int plus);
    void wideVector(const Instruction& i);
    void bits(const Instruction& i);

    // The x87 unit. Which register is on top is known while translating: a stretch is translated
    // again for every other top it is entered with.
    int top = 0, startTop = 0;
    uint8_t wholes = 0;  // of these numbers the exact whole one is kept as well
    uint8_t wides = 0;   // these are whole ones of 64 bits, or were worked out from such
    uint8_t asLoaded = 0;  // these are as they were loaded with their 80 bits, though they may have moved
    // What was stored last, and the instruction after that. Compilers round a number by storing it and
    // loading it again at once, and nobody has to wait for memory to get back what is still at hand.
    struct {
        uint64_t next = 0;
        Address address;
        int size = 0, value = 0;
    } stored87;
    int place87(int n) const { return (top + n) & 7; }
    int number(int n) const { return 16 + place87(n); }
    void changed(int n) {
        wholes &= uint8_t(~(1 << place87(n)));
        asLoaded &= uint8_t(~(1 << place87(n)));
    }
    void push87() { top = (top - 1) & 7; changed(0); wides &= uint8_t(~(1 << place87(0))); }
    bool isWide87(int n) const { return wides >> place87(n) & 1; }
    void setWide87(int n, bool is) { wides = uint8_t((wides & ~(1 << place87(n))) | int(is) << place87(n)); }
    bool isAsLoaded87(int n) const { return asLoaded >> place87(n) & 1; }
    void setAsLoaded87(int n, bool is) { asLoaded = uint8_t((asLoaded & ~(1 << place87(n))) | int(is) << place87(n)); }
    void pop87() { changed(0); top = (top + 1) & 7; }
    void storeTop();
    void floating(const Instruction& i);
    void arithmetic87(int op, int to, int a, int b);
    // What an instruction does with the top and st(from), or with the number in V0 where `from` is 8. `row`
    // is as the instructions number them, with 2 for a comparison, and 8 for the root of the top.
    void math87(int row, int to, int from);
    void copy87(int n);      // the top to st(n)
    void exchange87(int n);  // the top with st(n)
    // Leads there if all 80 bits of the top are noted down. T0 has to hold the top as it is.
    void ifExact(Label& to);
    void compare87(int a, int b);
    void storeWhole87(const Instruction& i, int size, bool cut);
    void round87();
    void help87(uint32_t what);
    void restoreFloat(const Instruction& i);
    // Of the first 16 the registers of the program; the others are here so that parts of longer
    // instructions may work on registers of ours as if they were the program's.
    int waiting[32], waitingSize[32] = {}, nextWaiter = 0;

    // Instructions that need more than a few lines.
    void compute(AluOp op, int size, Reg a, Second b, Reg result, bool needed, bool isAlone = false);
    void withCarryNarrow(bool sub, int size, Reg a, Second b, Reg result);
    void alu(const Instruction& i, AluOp op, Second b, bool keepCarry);
    template <typename F> void evenOrNot(int size, Reg at, const F& write, bool atOnce = false);
    void loadLocked(bool even, int size, Reg at, bool stores);
    void storeLocked(bool even, int size, Reg value, Reg at, Label& again);
    void swapUneven(int size, Reg value, Reg at);
    void changeAtOnce(AluOp op, int size, Second by, Reg at);
    template <typename F> void lockedChange(const Instruction& i, int size, const F& change, AluOp op = AluOp::Cmp, Second by = {false, 0, ZR});
    // What the ordered kinds of load and store of some processors reach.
    static bool isNear(int64_t offset) { return offset >= -256 && offset < 256; }
    void shift(const Instruction& i);
    void rotate(const Instruction& i);
    void shiftDouble(const Instruction& i);
    void bitTest(const Instruction& i);
    void multiply(const Instruction& i);
    void divide(const Instruction& i);
    void scan(const Instruction& i);
    void exchange(const Instruction& i);
    void compareExchange(const Instruction& i);
    void compareExchangePair(const Instruction& i);
    void exchangeAdd(const Instruction& i);
    bool hasFrame(uint64_t pc);
    bool comesAfterFrame(uint64_t pc);
    bool reaches(Body& body, uint64_t pc);
    bool beginsFrame(uint64_t pc);
    // The registers for the stack and for a frame on it, and those that functions need not leave as they were.
    static constexpr uint32_t THE_STACK = 1u << 4, THE_FRAME = 1u << 5, CALLED = 0xF07;
    uint32_t onStack = THE_STACK;  // registers that surely point there now
    bool isOnStack(const Instruction& i) const;
    void follow(const Instruction& i);
    uint32_t frameAt(int index);
    void findFree();
    void push(int size, Reg value);
    void pop(int size, Reg to);
    void string(const Instruction& i);
    void copyOrFill(const Instruction& i);
    void step(const Instruction& i, Reg pointer);
};

// The parts of x86 too rare to be written out in place.
void helpFlagsToStack(State*, uint32_t size);
void helpFlagsFromStack(State*, uint32_t size);
void helpLoadAh(State*, uint32_t);
void helpStoreAh(State*, uint32_t);
void helpRotateThroughCarry(State*, uint32_t sizeAndDirection);
void helpDivide(State*, uint32_t isSigned);
void helpCpuId(State*, uint32_t wideAndAvx);
void helpTimeStamp(State*, uint32_t);
void helpVector(State*, uint32_t codeAndRegisters);
void helpWide(State*, uint32_t codeAndRegisters);
void helpBits(State*, uint32_t spreads);
void helpControlRegister(State*, uint32_t);
void helpFloat(State*, uint32_t whatAndRegisters);
void helpCheckSum(State*, uint32_t size);
void helpDecimal(State*, uint32_t codeAndBase);

// What helpFloat is asked for besides the instructions named by their second byte after D9.
enum : uint32_t { SAVE_ENVIRONMENT = 0x100, LOAD_ENVIRONMENT, SAVE_FLOAT, LOAD_FLOAT, SAVE_EXTENDED, LOAD_EXTENDED, SAVE_ALL, LOAD_ALL, SAVE_DECIMAL, LOAD_DECIMAL, SAVE_PARTS, LOAD_PARTS, SAVE_WHOLE_EXACT, CUT_WHOLE_EXACT, LOAD_WHOLE_EXACT };
// And for arithmetic with all 80 bits, with the row, the place of the result from bit 4, and from bit 8
// the other operand, as `math87` takes them. The number that V0 holds is then in the second argument.
constexpr uint32_t EXACT_MATH = 0x1000;

}  // namespace cpu
