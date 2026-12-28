// What a method is compiled to, where its arguments go, and how compiled code is found again.
#pragma once
#include "runtime.h"

namespace clr {

// Kinds of values in registers, and how they are kept in memory.
enum class K : u8 { None, I32, I64, F32, F64 };
enum class M : u8 { I8, U8, I16, U16, I32, I64, F32, F64 };
constexpr u32 memorySize(M mem) { constexpr u8 sizes[] = {1, 1, 2, 2, 4, 8, 4, 8}; return sizes[int(mem)]; }
constexpr K kindOf(M mem) { return mem < M::I64 ? K::I32 : mem == M::I64 ? K::I64 : mem == M::F32 ? K::F32 : K::F64; }
constexpr bool isFloat(K kind) { return kind >= K::F32; }

// A plain value inside of another one.
struct Leaf { u32 offset; M mem; bool reference; };
bool isPlain(const Type* type);          // held in one register
M memoryOf(const Type* type);            // of a plain one
void leavesOf(Class* cls, u32 offset, std::vector<Leaf>& out);

// Arguments go where the standard for ARM64 puts them, so that compiled code and C++ call each other.
struct Place {
    enum : u8 { Integer, Floating, Stack } where;
    u8 number;                           // of the register
    M mem;
    u32 offset;                          // on the stack
    u32 from;                            // which part of the value
};
struct Passed {
    enum : u8 { Plain, Parts, Address } how = Plain;  // Address: of a copy that belongs to the callee
    u8 count = 0;
    Place parts[4];
    Type* type = nullptr;
};
struct Shape {
    std::vector<Passed> arguments;       // the object itself first
    Passed result;                       // Address: written to where register 8 points
    u32 stack = 0;
};
Shape shapeOf(const Sig* sig, Class* self);
const Shape* shapeOf(Method* method);
// As long as there is one, the shapes this thread makes for methods go again with it. Those of a
// whole game, each asked for a few times, would take more memory than its types.
class ShapesForNow {
public:
    ShapesForNow();
    ~ShapesForNow();
    ShapesForNow(const ShapesForNow&) = delete;
};

// Addresses that are known when the method is compiled, by what they are the address of.
// Words are a text of ours, and Raw is anything else: a function of the engine, or a piece of code.
enum class SymKind : u8 { ClassPtr, Table, MethodPtr, FieldPtr, Statics, Text, TypeObject, TypePtr, Entry, Words, Raw };

// Where the finished code tells an address, so that it can be kept and used again.
struct Fix {
    enum : u8 { Page, Low, Branch, Whole } how;  // Page and Low: the two halves of one address
    u8 size;                             // of the access that uses the lower half
    SymKind kind;
    u32 at;
    void* of;
    i64 plus;
};

struct Line { u32 at; i32 il; };         // compiled code from here on belongs to that place in the IL
struct Guarded {                         // a protected stretch of compiled code
    u32 start, end, handler, filter;
    u8 kind;
    Class* type;
    u32 ilTry, ilHandler, ilHandlerEnd;  // where it was in the IL
};

struct Compiler;
struct Code {
    Method* method = nullptr;
    u8* start = nullptr;
    u32 size = 0;
    u32 frame = 0;                       // 0: it has none, the return address is still in its register
    u32 outgoing = 0;                    // below the frame, for arguments
    i32 stackSlot = -1;                  // where the lowest address is kept when the frame grows
    Span<Guarded> guarded;
    Span<Line> lines;
    bool wrapper = false;                // not to be shown to anybody
};

const Code* findCode(u64 pc);
void publish(Code* code);                // in the order of addresses
u8* takeCode(size_t size);               // for pieces that belong to no method
// Bytes of the code of all methods so far, and how many of them came from the file with compiled code.
u64 methodCodeBytes();
u64 methodCodeBytesFromDisk();
i32 lineAt(const Code* code, u64 pc);

// The compiler. The entry can be called at once.
void* compile(Method* method, std::string* why = nullptr);
extern thread_local constinit Method* compiling;   // what this thread's compiler is at, for when it fails
class StoreWriter;
struct Needs {
    std::vector<Fix> fixes;              // what its code names
    std::vector<Method*> asked;          // what it calls without knowing whose method that will be
    std::vector<Class*> refused;         // what it hands to native code in a way we do not know
    std::vector<Class*> held;            // whose type it does more with than to compare it
};
// The same, but it is only written down for later, or only looked at when there is no store. What it
// needs is told, so that this can be prepared as well.
bool prepare(Method* method, StoreWriter* store, Needs& needs, std::string* why);
extern void (*whenCompiled)(const Compiler& compiler, const Code& code);   // for tests that want to look

// Pieces of machine code that cannot be said in C++.
struct Stubs {
    void* compile;                       // comes here with the method in x16
    void* resolveInterface;              // the interface method in x17
    void* invoke;                        // enter(code, frame of registers and stack)
    void* invokeReturn;                  // where compiled code comes back to it
    void* invokeThrown;                  // the same after an exception
    void* resume;                        // goes on in a handler
    void* callHandler;                   // runs a filter or a finally block
    void* handlerThrown;                 // leaves it after an exception
    // Rare work in the middle of something: these change no register but x16 and x17.
    void* shade;                         // tells the collector of x16
    void* shadeRange;                    // and of the values of class x17 at x16
    void* init;                          // runs the initializer of x17
    void* allocate;                      // makes an object with the table x17, gives it in x16
    void* throwIndex;                    // small calls that never come back
    void* throwNull;
    void* throwDivide;
    void* throwOverflow;
};
extern Stubs stubs;
void makeStubs();

// What the way into compiled code takes along.
struct Entering {
    u64 whole[9];                        // registers 0 to 8
    double real[8];
    const u64* stack;
    u64 stackWords;
    Thread* thread;
    u64 wholeResult[2];
    double realResult[4];
    Crossing* out;                       // where the code around this came from, when that keeps no chain
};
constexpr u32 ENTERING = 144;            // its address in the frame of the way in
using EnterCode = int (*)(void* code, Entering* entering);                // 1: an exception came out, see Thread.running
using CallHandler = int (*)(const void* handler, u64 frame, u64 outgoing, Object* exception, Handling* handling, Thread* thread);
using Resume = void (*)(const void* handler, u64 frame, u64 stack, Object* exception, Thread* thread);

void* specialCode(Method* method);       // of methods that are only a few instructions
void* delegateEntry(const Shape& shape, bool shifts);
void* veneer(void* function);            // a place within reach that goes on to a function of ours
void* behindVeneer(void* veneer);        // that function, or null
// What code outside may call; the handlers get all registers. The second one is for x64 code.
void* callbackPiece(const void* about, void* handler, void* foreign);
u64 addressOf(SymKind kind, void* of, i64 plus);

} // namespace clr
