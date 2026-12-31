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
// Addresses: references, pointers, native integers.
constexpr K K_PTR = sizeof(void*) == 8 ? K::I64 : K::I32;
constexpr M M_PTR = sizeof(void*) == 8 ? M::I64 : M::I32;

// A plain value inside of another one.
struct Leaf { u32 offset; M mem; bool reference; };
bool isPlain(const Type* type);          // held in one register
M memoryOf(const Type* type);            // of a plain one
void leavesOf(Class* cls, u32 offset, std::vector<Leaf>& out);

// Arguments go where the standard for ARM64 puts them, so that compiled code and C++ call each other.
// On x86 it is cdecl, and everything lies on the stack:
//  - Arguments from [esp] up, the object first, each rounded up to 4 bytes (I64 and F64 take 8, not
//    aligned further). The caller cleans, and the space is part of its frame: it pops nothing.
//  - A struct lies there whole (Passed::Inline, one Place): Place::size is not 0, and the value that
//    goes with it in a call is the address to copy from. The Param of such a place gives the address
//    of the copy among the arguments.
//  - Results: up to 4 bytes in eax, I64 in edx:eax, F32 and F64 in st0. A struct of 1, 2, 4 or 8
//    bytes comes back in eax(:edx) (Passed::Parts, numbers 0 and 1). Any other is written to where
//    result.parts[0] points, a hidden first argument at [esp] (Passed::Address).
struct Place {
    enum : u8 { Integer, Floating, Stack } where;
    u8 number;                           // of the register
    M mem;
    u32 offset;                          // on the stack
    u32 from;                            // which part of the value
    u32 size = 0;                        // x86: not 0 for a struct that lies on the stack whole
};
struct Passed {
    enum : u8 { Plain, Parts, Address, Inline } how = Plain;  // Address: of a copy that belongs to the callee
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
// x86 uses two of them, both on 4 bytes at any offset `at`: Branch is a rel32 (of call or jmp, the
// displacement is from at + 4), Whole an absolute address (imm32 or disp32). Those bytes are 0 until
// the code is settled.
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
// How far a return address is from the call that it is for: the engine looks up pc - CALL_BACK.
constexpr u32 CALL_BACK = CLR_X86 ? 1 : 4;

// Frames. ARM64: register 29 points to {the caller's, return address} at the bottom of the frame.
// x86 (every method has one, ebp chain):
//    [ebp+8...]   arguments          [ebp+4] return address        [ebp] the caller's ebp
//    [ebp-4]      the lowest address of the frame, kept up by the prologue and LocAlloc
//    below        slots and IR values, and at the bottom `outgoing` bytes for arguments of calls
//    esp = ebp - frame between calls, unless LocAlloc moved it.
// Code::frame is that distance, Code::stackSlot is 4 when the frame grows (it lies at ebp - stackSlot)
// and -1 otherwise. Code::size is a multiple of 4 (pad with int3).
// Compiled code keeps nothing in ebx, esi or edi: an exception goes on in a handler without bringing
// them back. The way in and callHandler save them for C++.
// A call to native code (CallInfo::Foreign, or anything that may be stdcall) saves esp in a slot of
// its own before and takes it from there afterwards.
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
// x86: compile and resolveInterface come with the Method* in eax and the arguments as the caller of
// the method left them (the object at [esp+4]); they end in a jump to the method. Compiled code
// calls C++ helpers directly, so shade, shadeRange, init and allocate stay null there. The throw
// ones are cdecl calls without arguments. Compiled code names a stub as SymKind::Raw, stubs.x.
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
#if CLR_X86
struct Entering {
    const u32* stack;                    // all arguments, as a Shape places them
    u32 stackWords;                      // in words of 4 bytes
    Thread* thread;
    u32 realBytes;                       // 4 or 8 when the result comes in st0, else 0
    u32 wholeResult[2];                  // eax, edx
    double realResult;                   // st0, as a double
    Crossing* out;                       // where the code around this came from, when that keeps no chain
};
constexpr i32 ENTERING = -16;            // its address relative to ebp of the way in (below ebx, esi, edi)
#else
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
#endif
// All three are cdecl functions on x86. A handler gets the exception in eax (ARM64: x0), a filter
// gives its answer in eax; `frame` becomes ebp, and esp is below callHandler's own by `outgoing`,
// which it records in handling->stack first (as on ARM64).
using EnterCode = int (*)(void* code, Entering* entering);                // 1: an exception came out, see Thread.running
using CallHandler = int (*)(const void* handler, uptr frame, uptr outgoing, Object* exception, Handling* handling, Thread* thread);
using Resume = void (*)(const void* handler, uptr frame, uptr stack, Object* exception, Thread* thread);

#if CLR_X86
// Code outside calls a callbackPiece, which hands this to `handler` (`foreign` is not used): the
// caller's arguments lie at `arguments`. It fills in the result and how many bytes the piece pops
// when it returns (0 for cdecl, all of them for stdcall).
struct CallbackResult { u32 whole[2]; double real; u32 realBytes; u32 pop; };
using CallbackHandler = void (*)(const void* about, const u32* arguments, CallbackResult* result);
#endif

void* specialCode(Method* method);       // of methods that are only a few instructions
void* delegateEntry(const Shape& shape, bool shifts);
void* veneer(void* function);            // a place within reach that goes on to a function of ours
void* behindVeneer(void* veneer);        // that function, or null
// What code outside may call; the handlers get all registers. The second one is for x64 code.
void* callbackPiece(const void* about, void* handler, void* foreign);
u64 addressOf(SymKind kind, void* of, i64 plus);

} // namespace clr
