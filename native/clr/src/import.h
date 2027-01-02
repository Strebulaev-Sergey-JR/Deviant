// Turns the IL of a method, and of the small ones it calls, into the compiler's inner form.
#pragma once
#include <map>
#include <set>

#include "il.h"
#include "ir.h"

namespace clr {

// What lies on the stack of the IL. Structs lie in a slot of their own that nobody else has.
struct Value {
    Ins* ins = nullptr;
    Type* type = nullptr;
    Slot* slot = nullptr;
    Method* function = nullptr;   // of ldftn
    Type* token = nullptr;        // of ldtoken with a type
    bool isStruct() const { return slot != nullptr; }
};

struct Outside;
struct Written;

struct Importer {
    struct Entry { Slot* slot; Type* type; };
    struct Point { Block* block = nullptr; std::vector<Entry> stack; bool known = false, done = false; };
    struct Argument { Value value; Slot* slot = nullptr; Type* type = nullptr; };
    struct Level {
        Method* method;
        Image* image;
        Context context;
        Body body;
        std::map<u32, Point> points;
        std::vector<Argument> arguments;
        std::vector<Slot*> locals;
        std::vector<Type*> localTypes;
        std::vector<u32> waiting;
        Block* leave = nullptr;       // of an inlined one: where its return goes
        Slot* result = nullptr;
        Value answer;
        Level* outer = nullptr;
        int depth = 0;
        i32 region = -1;
        Slot* monitor = nullptr;
        Slot* variable = nullptr;     // where the arguments of any number are written down
        const Written* written = nullptr;  // the method was made at run time
    };

    Compiler& c;
    Block* now = nullptr;             // where the next instruction goes; null after a jump away
    Level* level = nullptr;
    std::vector<Value> stack;
    bool failed = false;
    std::string why;
    u32 inlined = 0;
    std::set<Method*> notInlined;     // tried and found unfit
    Method* culprit = nullptr;
    // What the instructions in front of the next one said about it.
    u8 ordered = 0;
    bool readOnly = false;
    Class* constrained = nullptr;
    bool tailed = false;

    explicit Importer(Compiler& compiler) : c(compiler) {}
    bool run();

    // ---- Small pieces
    Ins* place(Ins* ins);
    Ins* emit(Op op, K kind, Ins* a = nullptr, Ins* b = nullptr, Ins* c = nullptr);
    Ins* number(K kind, i64 value) { return place(c.constant(kind, value)); }
    Ins* symbol(SymKind kind, void* of, i64 plus = 0);
    Ins* slotAddress(Slot* slot, i64 plus = 0);
    Ins* offset(Ins* address, i64 by);
    Ins* load(M mem, Ins* address, i64 by, const void* alias, u8 flags);
    void store(M mem, Ins* address, i64 by, Ins* value, const void* alias, u8 flags);
    Ins* compare(Cond cond, Ins* a, Ins* b);
    void check(Exit exit, Cond cond, Ins* a, Ins* b);
    void nullCheck(Ins* object);
    Slot* temporary(Type* type);
    Value loadValue(Type* type, Ins* address, i64 by, const void* alias, u8 flags);
    void storeValue(Type* type, Ins* address, i64 by, const Value& value, const void* alias, u8 flags);
    void zero(Ins* address, Type* type);
    Ins* addressOf(const Value& value);        // of a struct, or of a copy of anything else
    Ins* convert(const Value& value, Type* to);
    Ins* asKind(Ins* ins, K kind, bool isSigned = true);
    void jump(Block* to);
    void branch(Cond cond, Ins* a, Ins* b, Block* yes, Block* no);
    void unreachable();
    Block* fresh(bool cold = false);
    void rarely(Cond cond, Ins* a, Ins* b, const std::function<void()>& slow);
    Ins* help(void* function, K ret, std::initializer_list<Ins*> arguments, bool returns = true);
    template <class F> Ins* helper(F* function, K ret, std::initializer_list<Ins*> arguments, bool returns = true) {
        return help(reinterpret_cast<void*>(function), ret, arguments, returns);
    }
    void initClass(Class* cls);
    bool unsupported(const char* text);
    void missingHere();                        // raises what the type system complains about

    void push(Ins* ins, Type* type) { stack.push_back({ins, type}); }
    void push(const Value& value) { stack.push_back(value); }
    Value pop();

    // What a number in the code stands for.
    static Class* classFor(const Level& in, u32 token);
    static Method* methodFor(const Level& in, u32 token);
    static Field* fieldFor(const Level& in, u32 token);

    // ---- Bodies
    bool importBody(Level& own);
    bool prepare(Level& own);
    void regionsOf(Level& own);
    i32 regionAt(u32 at) const;
    Block* blockFor(u32 target, u32 from);
    void enter(u32 target, u32 from);          // leaves the stack for it and jumps
    void leaveStack(Point& point);
    void importPoint(u32 at);
    void importReturn(u32 at);
    void importLeave(u32 at, u32 target);
    void endHandler(Handler* handler);                // a jump to the end of its finally or fault block
    bool one(const il::Instruction& ins, const il::Instruction* next);
    void importHandlers(i32 region);

    // ---- Methods without IL of their own (marshal.cpp)
    bool importMade(Level& own);
    void importAsync(Level& own);
    void importNative(const Outside& outside, Sig* sig, std::vector<Value>& arguments, Ins* target);
    void callOutside(Sig* sig, std::vector<Value>& arguments, Ins* target);

    // ---- Instructions
    void binary(u16 op);
    void shift(u16 op);
    void conversion(u16 op);
    void conditional(u16 op, u32 at, u32 target, u32 next);
    void loadField(u32 token, bool address);
    void storeField(u32 token);
    void staticField(u32 token, u16 op);
    Ins* elementAddress(const Value& array, const Value& index, u32 size, bool plain, u8* shift, Ins** scaled);
    void loadElement(Type* type, M mem);
    void storeElement(Type* type, M mem);
    void elementPointer(Class* cls);
    void importBox(Class* cls);
    void unboxAny(Class* cls);
    Ins* unboxAddress(const Value& object, Class* cls);
    void castTo(Class* cls, bool soft);
    void token(u32 token);
    Ins* newObject(Class* cls);

    // ---- Calls (calls.cpp)
    void importCall(u32 token, u16 op, Class* constrained, u32 at);
    void importNew(u32 token);
    void importPointerCall(u32 token);
    bool tailToItself(u32 token, u32 at);
    void callVariable(Method* method, u32 token);
    void call(Method* method, std::vector<Value>& arguments, bool virtually);
    void emitCall(CallInfo* info, const Shape& shape, Type* ret, std::vector<Value>& arguments, Ins* target);
    bool tryInline(Method* method, std::vector<Value>& arguments);
    bool intrinsic(Method* method, std::vector<Value>& arguments);
    bool arrayCall(Method* method, std::vector<Value>& arguments);
    bool coreIntrinsic(Method* method, std::vector<Value>& arguments);   // core_intrinsics.cpp
};

bool neverReturns(Method* method);

const void* aliasOf(M mem);                          // of the items of an array
// Lengths and the tables of objects never change, so they are read once.
extern const char aliasLength, aliasReferences, aliasTable, aliasBounds;

} // namespace clr
