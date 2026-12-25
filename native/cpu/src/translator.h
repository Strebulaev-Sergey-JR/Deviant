// Turns one stretch of x86 code into ARM code.
#pragma once
#include <functional>
#include <memory>
#include <vector>

#include "a64.h"
#include "cpu.h"
#include "x86.h"

namespace cpu {

// Code that every stretch shares.
struct Shared {
    const uint32_t* link = nullptr;    // leaves to connect a jump with where it goes: the key of that lies behind the call
    const uint32_t* linkCall = nullptr;  // the same for a call, where the key lies CALL_KEY words further
    const uint32_t* again = nullptr;   // leaves for another look at the program's code
    const uint32_t* lookup = nullptr;  // leaves to find where register TARGET points
    const uint32_t* stop = nullptr;    // leaves with a reason
    const uint32_t* help = nullptr;    // calls a function and comes back
    const uint32_t* missed = nullptr;  // returns to PLACE, which is not the return address noted down last
    // Changes some of the highest bits of the return addresses that are noted down, in each room for
    // code others. So nobody goes from one room back to another, which may be gone by then.
    uint64_t tag = 0;
    void (*enter)(State*, const void*) = nullptr;
    // The list of all stretches, for `lookup` to look into before it leaves.
    const uint64_t* list = nullptr;
};

struct TableEntry {
    uint64_t pc;
    const void* code;
};
constexpr int TABLE_BITS = 13;

// The list starts with how far a key times HASH is shifted down for its place, and has its entries
// from the third word on. Whatever is not in its place is in one of those behind it.
constexpr uint64_t HASH = 0x9E3779B97F4A7C15;
constexpr int NEARBY = 4;  // so many `lookup` tries

// A jump whose place in memory is known when the stretch it goes to is. Until then it is a call of
// `link`, and either way the key of that stretch lies behind it.
struct Site {
    uint32_t* at;
    uint32_t* branch = nullptr;  // the one on a condition that leads only here, if it can go straight too
    bool calls = false;          // it is a call, and its key lies behind the way on from there
};

// From this word of a stretch on, the code belongs to the instruction at `pc`.
struct Mark {
    uint64_t word : 16, pc : 10;  // from the first word that was written, and from the start of the program's code
    uint64_t top : 3;             // of the x87 stack
    uint64_t added : 1;           // the carry is not the other way round
    uint64_t waiting : 24;        // of each waiting place, whose it is, whether it is double, and whether it is used
};

class Translator : public Assembler {
public:
    Translator(const Options& options, const Shared& shared) : options(options), shared(shared) {}
    static constexpr int LONGEST = 64;  // instructions in one stretch

    // What is translated is named by its address together with the top of the x87 stack.
    static constexpr int TOP_AT = 60;
    static uint64_t keyOf(uint64_t pc, uint32_t top) { return pc | uint64_t(top) << TOP_AT; }

    // Returns the start of the code, or nothing if there was no room. `end` is where reading ended.
    const uint32_t* translate(uint64_t key, uint64_t& end, bool once);
    uint64_t instructions = 0;
    // Some of the program's code changed.
    void forget() { framePlaces.clear(); }
    // Of the last stretch:
    std::vector<Mark> marks;
    std::vector<Site> sites;
    Care care = Care::None;
    // So many words lie before the start of code that needs care: a place for its first word, a sum
    // of the program's code, and from the fourth on a way to leave for another look at that.
    uint32_t ahead = 0;
    static constexpr uint32_t WAY_AGAIN = 3;

    // Whether the program's code is still what gave that sum, and needs the same care.
    bool isSame(uint64_t pc, size_t length, const uint32_t* sum, Care care) const;

    // Gives back `enter`, which threads may use at any moment: it is for the caller to announce it,
    // once all of this can be run.
    static decltype(Shared::enter) writeShared(Assembler& a, Shared& shared, bool wide);
    // How many words behind a call the key of where it goes lies.
    static int callKey(bool wide) { return wide ? 4 : 6; }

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
    struct Late {
        Label from;
        Carry carry;
        uint32_t pc;
        int top;
        std::function<void()> write;
    };

    const Options& options;
    const Shared& shared;
    std::vector<Instruction> code;
    std::vector<uint8_t> live;  // flags that somebody looks at after each instruction
    std::vector<std::unique_ptr<Late>> late;
    std::vector<std::unique_ptr<Label>> ways;
    uint64_t start = 0;
    const uint32_t *firstWord = nullptr, *startCode = nullptr;
    Carry carry = Carry::Subtracted;
    bool wrote = false;
    uint8_t source[LONGEST * 15];  // the program's code as it was read
    size_t sourceSize = 0;
    uint32_t current = 0;  // the instruction being written, from the start of the stretch
    uint8_t wanted = 0;  // the entry of `live` for the instruction being written
    bool flagsLeave = true;  // whoever comes after the stretch may look at the flags
    // Where hasFrame has been, and what it found there.
    std::vector<uint64_t> framePlaces;
    bool framed = false;

    // The program's code is asked for in larger pieces, since asking takes longer than reading.
    mutable uint8_t piece[512];
    mutable uint64_t pieceFrom = 0;
    mutable size_t pieceSize = 0, pieceAsked = 0;

    // Up to 15 bytes, as many as an instruction can have.
    const uint8_t* read(uint64_t pc, size_t& size) const;
    Care careOf(uint64_t pc, size_t length) const;
    static uint64_t sumOf(const uint8_t* bytes, size_t size);
    void wayAgain();
    void lookAtItself();
    uint16_t wantedAt(uint64_t pc) const;
    bool wants(uint8_t flags) const { return wanted & flags; }

    void mark(uint32_t pc);
    void write(const Instruction& i);

    // Where execution goes on.
    void go(uint64_t target);
    void goTo(Reg target, bool calls = false);
    void noteCall(uint64_t next, Label& back);
    void comeBack(uint64_t next);
    void callTo(uint64_t target, uint64_t next);
    void goBack();
    void addTop();
    void leave(Stop reason, uint64_t pc);
    // A place for what is written at the end to come back to.
    Label* wayBack() { return ways.emplace_back(std::make_unique<Label>()).get(); }
    Label& atEnd(std::function<void()> write);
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
    int place87(int n) const { return (top + n) & 7; }
    int number(int n) const { return 16 + place87(n); }
    void changed(int n) { wholes &= uint8_t(~(1 << place87(n))); }
    void push87() { top = (top - 1) & 7; changed(0); }
    void pop87() { changed(0); top = (top + 1) & 7; }
    void storeTop();
    void floating(const Instruction& i);
    void arithmetic87(int op, int to, int a, int b);
    void compare87(int a, int b);
    void storeWhole87(const Instruction& i, int size, bool cut);
    void round87();
    void help87(uint32_t what);
    void restoreFloat(const Instruction& i);
    // Of the first 16 the registers of the program; the others are here so that parts of longer
    // instructions may work on registers of ours as if they were the program's.
    int waiting[32], waitingSize[32] = {}, nextWaiter = 0;

    // Instructions that need more than a few lines.
    void compute(AluOp op, int size, Reg a, Second b, Reg result, bool needed);
    void withCarryNarrow(bool sub, int size, Reg a, Second b, Reg result);
    void alu(const Instruction& i, AluOp op, Second b, bool keepCarry);
    void evenOrNot(int size, Reg at, const std::function<void(bool)>& write);
    void loadLocked(bool even, int size, Reg at);
    void storeLocked(bool even, int size, Reg value, Reg at, Label& again);
    void swapUneven(int size, Reg value, Reg at);
    void lockedChange(const Instruction& i, int size, const std::function<void()>& change);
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
    void findFree(uint64_t end);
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
enum : uint32_t { SAVE_ENVIRONMENT = 0x100, LOAD_ENVIRONMENT, SAVE_FLOAT, LOAD_FLOAT, SAVE_EXTENDED, LOAD_EXTENDED, SAVE_ALL, LOAD_ALL, SAVE_DECIMAL, LOAD_DECIMAL, SAVE_PARTS, LOAD_PARTS };

}  // namespace cpu
