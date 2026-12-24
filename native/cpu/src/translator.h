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
    const uint32_t* link = nullptr;    // leaves to connect a jump with where it goes
    const uint32_t* lookup = nullptr;  // leaves to find where register TARGET points
    const uint32_t* stop = nullptr;    // leaves with a reason
    const uint32_t* help = nullptr;    // calls a function and comes back
    void (*enter)(State*, const void*) = nullptr;
};

struct TableEntry {
    uint64_t pc;
    const void* code;
};
constexpr int TABLE_BITS = 13;

// A jump whose place in memory is known when the stretch it goes to is.
struct Site {
    uint32_t* at;
    uint64_t target;
};

// From this word of a stretch on, the code belongs to the instruction at `pc`.
struct Mark {
    uint32_t word;
    uint32_t pc;  // from the start of the stretch
};

class Translator : public Assembler {
public:
    Translator(const Options& options, const Shared& shared) : options(options), shared(shared) {}

    // Returns the start of the code, or nothing if there was no room. `end` is where reading ended.
    const uint32_t* translate(uint64_t pc, std::vector<Site>& sites, uint64_t& end);
    uint64_t instructions = 0;
    std::vector<Mark> marks;  // of the last stretch

    static void writeShared(Assembler& a, Shared& shared);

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
        std::function<void()> write;
    };

    const Options& options;
    const Shared& shared;
    std::vector<Instruction> code;
    std::vector<uint8_t> live;  // flags that somebody looks at after each instruction
    std::vector<std::unique_ptr<Late>> late;
    std::vector<Site>* sites = nullptr;
    uint64_t start = 0;
    const uint32_t* startCode = nullptr;
    Carry carry = Carry::Subtracted;
    uint32_t current = 0;  // the instruction being written, from the start of the stretch
    uint8_t wanted = 0;  // the entry of `live` for the instruction being written

    size_t read(uint64_t pc, uint8_t* to) const { return options.read(options.context, pc, to, 15); }
    uint8_t wantedAt(uint64_t pc) const;
    bool wants(uint8_t flags) const { return wanted & flags; }

    void mark(uint32_t pc);
    void write(const Instruction& i);

    // Where execution goes on.
    void go(uint64_t target);
    void goTo(Reg target);
    void leave(Stop reason, uint64_t pc);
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
    void load(int size, Reg to, Place from, bool ordered);
    void store(int size, Reg from, Place to, bool ordered);
    Reg get(const Instruction& i, const Operand& o, int size, Reg spare, Place& at);
    Reg extended(Reg from, int size, bool isSigned, Reg to);
    void set(const Instruction& i, const Operand& o, int size, Reg value, const Place& at);
    Second second(const Instruction& i, int size, Reg spare, Place& at);
    Reg inRegister(const Second& s, int size, Reg spare);

    // Instructions that need more than a few lines.
    void compute(AluOp op, int size, Reg a, Second b, Reg result, bool needed);
    void withCarryNarrow(bool sub, int size, Reg a, Second b, Reg result);
    void alu(const Instruction& i, AluOp op, Second b, bool keepCarry);
    void evenOrNot(int size, Reg at, const std::function<void(bool)>& write);
    void loadLocked(bool even, int size, Reg at);
    void storeLocked(bool even, int size, Reg value, Reg at, Label& again);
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
void helpCpuId(State*, uint32_t wide);
void helpTimeStamp(State*, uint32_t);

}  // namespace cpu
