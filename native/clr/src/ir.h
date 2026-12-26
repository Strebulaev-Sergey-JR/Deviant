// What a method looks like inside of the compiler: values that are computed once each, in blocks.
#pragma once
#include <functional>

#include "code.h"

namespace clr {

enum class Op : u8 {
    Nop, Const, Sym, SlotAddr, Param, Phi,
    // Arithmetic; the kind tells the width.
    Add, Sub, Mul, Div, DivU, Rem, RemU, And, Or, Xor, Shl, Shr, ShrU, Neg, Not, MulHigh,
    AddOvf, SubOvf, MulOvf, AddOvfU, SubOvfU, MulOvfU,   // leave through the overflow exit
    Sext8, Sext16, Zext8, Zext16, Sext32, Zext32, Trunc,
    IntToF, UIntToF, FToInt, FToUInt, FToF, Bits,
    FAdd, FSub, FMul, FDiv, FNeg, FAbs, FSqrt, FFloor, FCeil, FTrunc, FRound, FMin, FMax, FMadd,
    Cmp,                                                 // 0 or 1 by cond
    Select,                                              // in[0] ? in[1] : in[2]
    Check,                                               // leaves by exit when the comparison holds
    Load, Store, StoreRef, Copy, Zero, NullCheck, Fence,
    AtomicExchange, AtomicCompare, AtomicAdd,
    New, InitClass, LocAlloc, Call, Result, HandlerEntry,
    Jump, Branch, Switch, Return, EnterTry, CallFinally, EndFinally, EndFilter, Unreachable,
};

enum class Cond : u8 { Eq, Ne, Lt, Le, Gt, Ge, LtU, LeU, GtU, GeU, FEq, FNe, FLt, FLe, FGt, FGe, FLtU, FLeU, FGtU, FGeU };  // F..U: or not comparable
Cond opposite(Cond cond);
Cond swapped(Cond cond);

enum class Exit : u8 { Index, Null, Divide, Overflow, Conversion };

struct Block;
struct Ins;
struct Interval;        // see allocate.h

struct Slot {
    u32 size = 8, align = 8;
    Type* type = nullptr;
    bool exposed = false;
    i32 offset = -1;         // from the frame, once it is placed
    i32 first = -1;          // number of its first promoted part
    std::vector<Leaf> leaves;
};

struct CallInfo {
    enum : u8 { Direct, Virtual, Interface, Pointer, Help, Foreign } how = Direct;
    Method* method = nullptr;
    void* help = nullptr;    // a function of the engine
    std::vector<Place> places;
    std::vector<Ins*> results;
    std::vector<Place> resultPlaces;
    u32 stack = 0;
    bool returns = true;
    bool managed = true;     // small numbers come back whole
};

enum : u8 {
    MAY_BE_NULL = 1,         // the access itself finds out
    ORDERED = 2,             // other threads see it in its place among the others
    NOT_NULL = 4,            // of a value: a reference that is one
    CONTAINED = 8,           // told with its user, needs no register
    FRESH = 16,              // of an address: an object nobody else knows yet
};

struct Ins {
    Op op = Op::Nop;
    K kind = K::None;
    M mem = M::I64;
    Cond cond = Cond::Eq;
    u8 flags = 0;
    u8 shift = 0;            // of the second operand, or of an index
    SymKind sym = SymKind::Raw;
    Exit exit = Exit::Index;
    u32 id = 0;
    Ins* in[3] = {};
    i64 imm = 0;             // a number, or what is added to an address
    void* ref = nullptr;
    const void* alias = nullptr;  // loads and stores of different things do not disturb each other
    CallInfo* call = nullptr;
    std::vector<Ins*>* list = nullptr;  // of a phi or a call
    Block* block = nullptr;
    Ins *before = nullptr, *after = nullptr;
    i32 il = -1;
    u32 uses = 0;
    Interval* interval = nullptr;
    i32 position = 0;
    Class* exact = nullptr;  // the class of the object, when it is known for certain
};

template <class F> void eachInput(Ins* ins, F each) {
    for (Ins*& input : ins->in) if (input) each(input);
    if (ins->list) for (Ins*& input : *ins->list) if (input) each(input);
}

// A value on its way from one place to another. Several are done at once, as if none of them
// disturbed the others.
struct Spot {
    enum : u8 { Nowhere, Register, Frame, Outgoing, Incoming, Again } where = Nowhere;  // Again: made anew
    u8 number = 0;           // of the register, reals from 32 on
    i32 offset = 0;
    const Ins* made = nullptr;
    bool operator==(const Spot& other) const { return where == other.where && number == other.number && offset == other.offset && made == other.made; }
};
struct Move { Spot from, to; M mem; };

struct Region { i32 parent = -1; u32 start, end; Block* enter = nullptr; std::vector<int> clauses; };
struct Handler { Clause clause; Class* type = nullptr; Block* entry = nullptr; Block* filter = nullptr; Block* leave = nullptr; Slot* exception = nullptr; Slot* back = nullptr; };

struct Block {
    u32 id = 0;
    Ins *first = nullptr, *last = nullptr;
    std::vector<Block*> before, after;
    std::vector<Move> arriving, leaving;  // done at its start and at its end
    i32 region = -1;         // the innermost protected stretch around it
    i32 handler = -1;        // it is where this one starts
    bool isFilter = false, cold = false, reached = false;
    Block* idom = nullptr;
    std::vector<Block*> children;
    i32 order = -1, depth = 0;
    Block* loop = nullptr;   // the head of the innermost loop around it
    i32 from = 0, to = 0;    // positions, once it has them
    u32 at = 0;              // in the finished code
};

// Yes or no for each value in each block.
class Bits {
public:
    Bits() = default;
    Bits(size_t rows, size_t values) : words((values + 63) / 64), all_(rows * words) {}
    u64* operator[](size_t row) { return all_.data() + row * words; }
    const u64* operator[](size_t row) const { return all_.data() + row * words; }
    static bool has(const u64* row, size_t n) { return row[n / 64] >> (n % 64) & 1; }
    static void set(u64* row, size_t n) { row[n / 64] |= 1ull << (n % 64); }
    size_t words = 0;                    // of a row
private:
    std::vector<u64> all_;
};

struct Compiler {
    Arena arena;
    Method* method = nullptr;
    const Shape* shape = nullptr;
    std::vector<Block*> blocks;
    std::vector<Slot*> slots;
    std::vector<Region> regions;
    std::vector<Handler*> handlers;
    std::vector<Interval*> intervals;
    std::vector<std::vector<Ins*>*> lists;
    std::vector<CallInfo*> calls;
    std::string failure;     // why it could not be compiled at all
    bool ahead = false;      // the code is kept: nothing may depend on how far the program got
    bool usesStack = false;  // the frame grows while it runs
    u64 used = 0;            // registers, reals from 32 on
    std::vector<std::pair<i32, Move>> between;  // moves in front of the instruction at a position
    u32 next = 1;
    i32 il = -1;

    ~Compiler();
    Block* newBlock();
    Slot* newSlot(u32 size, u32 align, Type* type = nullptr);
    Ins* make(Op op, K kind, Ins* a = nullptr, Ins* b = nullptr, Ins* c = nullptr);
    std::vector<Ins*>* newList();
    CallInfo* newCall();
    void append(Block* block, Ins* ins);
    void insertBefore(Ins* place, Ins* ins);
    void insertAfter(Ins* place, Ins* ins);
    void remove(Ins* ins);
    Ins* constant(K kind, i64 value);
    static void link(Block* from, Block* to);
    std::string print() const;

    // The steps, in their order.
    bool import();
    void order();            // leaves out what is not reached, and numbers the rest
    void dominators();
    void promote();
    void optimize();
    void lower();
    void allocate();
    void layout();
    std::vector<u32> words;
    std::vector<Fix> fixes;
    std::vector<Method*> asked;  // called by way of an object's table
    std::vector<Class*> refused;  // cannot be handed to native code
    Code* emit();
};

// The same value in a simpler way, or itself.
Ins* simplify(Compiler& compiler, Ins* ins);
bool isPure(const Ins* ins);
bool isEnd(const Ins* ins);
i64 foldInt(Op op, K kind, i64 a, i64 b, bool* good);
bool compareInt(Cond cond, K kind, i64 a, i64 b);
double asDouble(const Ins* constant);
i64 bitsOf(K kind, double value);

} // namespace clr
