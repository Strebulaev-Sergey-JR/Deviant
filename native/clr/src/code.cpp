// Where compiled code lies, and how methods get there. The machine code around it is in code_a64.cpp
// and, for x86, in stubs_x86.cpp.
#include "backend.h"
#include "helpers.h"
#include "icalls.h"
#include "marshal.h"
#include "store.h"
#include "threads.h"

namespace clr {

Stubs stubs;

// The first part of the code's memory is for pieces that belong to no method, the rest for methods.
static constexpr size_t PIECES = 24 << 20;
static constexpr u32 MOST_CODES = 1 << 20;

std::recursive_mutex codeLock;
std::unordered_map<void*, Method*> owners;  // of the places methods can be called at before they are compiled
std::vector<sys::FramedCode> framedPieces;

namespace {

u8 *pieceAt, *pieceEnd, *pieceReady, *codeAt, *methodReady;
const Code** codes;                      // in the order of their addresses, only ever added to
std::atomic<u32> codeCount;
std::atomic<u64> codeBytes, codeBytesFromDisk;

u8* take(u8*& at, u8*& ready, const u8* end, size_t size) {
    u8* const start = at;
    if (start + size > end) fatal("there is no room for more code");
    at += alignUp(size, 16);
    if (at > ready) {
        const size_t more = alignUp(size_t(at - ready), 256 << 10);
        if (!sys::commit(ready, more)) fatal("there is no memory for code");
        ready += more;
    }
    return start;
}

} // namespace

u64 methodCodeBytes() { return codeBytes.load(std::memory_order_relaxed); }
u64 methodCodeBytesFromDisk() { return codeBytesFromDisk.load(std::memory_order_relaxed); }

u8* takeCode(size_t size) {
    const Guard guard(codeLock);
    return take(pieceAt, pieceReady, pieceEnd, size);
}

u8* placePiece(const void* code, size_t size, u32 frame) {
    const Guard guard(codeLock);
    u8* const at = takeCode(size);
    memcpy(at, code, size);
    sys::flushCode(at, size);
    if (frame) framedPieces.push_back({u64(uintptr_t(at)), u32(size), frame});
    return at;
}

static bool frameAt(u64 pc, sys::FramedCode* out) {
    if (const Code* const code = findCode(pc)) {
        *out = {u64(uintptr_t(code->start)), code->size, code->frame};
        return code->frame;
    }
    const Guard guard(codeLock);
    for (const sys::FramedCode& one : framedPieces) if (pc >= one.start && pc < one.start + one.size) { *out = one; return true; }
    return false;
}

const Code* findCode(u64 pc) {
    u32 low = 0, high = codeCount.load(std::memory_order_acquire);
    while (low < high) {
        const u32 middle = (low + high) / 2;
        if (u64(uintptr_t(codes[middle]->start)) <= pc) low = middle + 1;
        else high = middle;
    }
    if (!low) return nullptr;
    const Code* const code = codes[low - 1];
    return pc < u64(uintptr_t(code->start)) + code->size ? code : nullptr;
}

i32 lineAt(const Code* code, u64 pc) {
    const u32 at = u32(pc - u64(uintptr_t(code->start)));
    i32 il = -1;
    for (const Line& line : code->lines) {
        if (line.at > at) break;
        il = line.il;
    }
    return il;
}

u64 addressOf(SymKind kind, void* of, i64 plus) {
    const auto number = [&](const void* at) { return u64(uintptr_t(at)) + u64(plus); };
    switch (kind) {
        case SymKind::Table: return number(tableOf(static_cast<Class*>(of)));
        case SymKind::Statics: return number(staticsOf(static_cast<Class*>(of)));
        case SymKind::Text: return u64(uintptr_t(literal(static_cast<Image*>(of), u32(plus))));
        case SymKind::TypeObject: { Class* const cls = static_cast<Class*>(of); return u64(uintptr_t(typeObject(plus ? &cls->byref : &cls->type))); }
        case SymKind::TypePtr: { Class* const cls = static_cast<Class*>(of); return u64(uintptr_t(plus ? &cls->byref : &cls->type)); }
        case SymKind::Entry: return number(entryOf(static_cast<Method*>(of)));
        default: return number(of);
    }
}

// Writes the addresses into the code, which knows where it is by now.
std::vector<u64> addressesOf(const std::vector<Fix>& fixes) {
    std::vector<u64> all;
    for (const Fix& fix : fixes) all.push_back(addressOf(fix.kind, fix.of, fix.plus));
    return all;
}
// False, with [why], when a class that the code names cannot be set up: something it needs is missing.
static bool publish(Code* code, std::vector<u32>& words, const std::vector<Fix>& fixes, std::string* why) {
    // Finding the addresses takes other locks, so it comes first.
    const std::vector<u64> addresses = addressesOf(fixes);
    for (size_t k = 0; k < fixes.size(); k++) {
        if (addresses[k] != u64(fixes[k].plus) || (fixes[k].kind != SymKind::Table && fixes[k].kind != SymKind::Statics)) continue;
        if (why) *why = nameOf(code->method, true) + ": " + nameOf(static_cast<Class*>(fixes[k].of)) + " cannot be set up, as something it needs is not there";
        return false;
    }
    const Guard guard(codeLock);
    code->start = take(codeAt, methodReady, sys::codeEnd(), code->size);
    settle(words.data(), code->start, fixes, addresses);
    memcpy(code->start, words.data(), code->size);
    sys::flushCode(code->start, code->size);
    const u32 count = codeCount.load(std::memory_order_relaxed);
    if (count == MOST_CODES) fatal("there are too many methods");
    if (!(count % 512)) sys::commit(reinterpret_cast<u8*>(codes + count), 4096);
    codes[count] = code;
    codeBytes.fetch_add(code->size, std::memory_order_relaxed);
    codeCount.store(count + 1, std::memory_order_release);
    return true;
}

// ---- Compiling

static std::recursive_mutex compileLock;

static Code* translate(Compiler& compiler, Method* method, std::string* why) {
    compiler.method = method;
    if (compiler.import()) {
        compiler.order();
        compiler.dominators();
        if (Code* const code = generate(compiler)) return code;
        compiler.failure = nameOf(method) + ": " + compiler.failure;
    }
    if (why) *why = compiler.failure;
    return nullptr;
}

// Code on disk is for one kind of function behind an internal call, and none is for what the program
// puts together while it runs.
static bool storable(Method* method) {
    if (method->special == Special::Synthetic || method->special == Special::Written) return false;
    bool foreign = sys::WINDOWS;
    return !method->isInternal() || (internalFor(method, &foreign) && foreign == sys::WINDOWS);
}

thread_local constinit Method* compiling = nullptr;

bool prepare(Method* method, StoreWriter* store, Needs& needs, std::string* why) {
    const Guard guard(compileLock);
    if (specialCode(method)) return true;
    const ShapesForNow shapes;
    Compiler compiler;
    compiler.ahead = true;
    compiling = method;
    Code* const code = translate(compiler, method, why);
    compiling = nullptr;
    if (!code) return false;
    if (store) store->add(compiler, *code);
    needs = {std::move(compiler.fixes), std::move(compiler.asked), std::move(compiler.refused), {}};
    for (const Block* const block : compiler.blocks) {
        for (Ins* ins = block->first; ins; ins = ins->after) {
            if (ins->op != Op::Cmp) eachInput(ins, [&](const Ins* used) { if (used->op == Op::Sym && used->sym == SymKind::TypeObject && !used->imm) needs.held.push_back(static_cast<Class*>(used->ref)); });
        }
    }
    delete code;
    return true;
}

void* compile(Method* method, std::string* why) {
    if (void* const done = method->code.load(std::memory_order_acquire)) return done;
    const Guard guard(compileLock);
    if (void* const done = method->code.load(std::memory_order_acquire)) return done;
    if (void* const piece = specialCode(method)) {
        method->code.store(piece, std::memory_order_release);
        redirect(method, piece);
        return piece;
    }
    Compiler compiler;
    const bool fit = storable(method);
    Code* code = fit ? storedCode(method, compiler.words, compiler.fixes) : nullptr;
    const bool stored = code;
    // What is written down for the next start may not depend on how far this one got.
    const bool keeps = !stored && fit && keepingCode();
    std::vector<u32> plain;                  // without the addresses of this start
    if (!code) {
        Method* const outer = compiling;
        compiling = method;
        compiler.ahead = keeps;
        code = translate(compiler, method, why);
        compiling = outer;
        if (!code) return nullptr;
        // Until here they were the compiler's, and would go with it.
        const Guard types(typeLock);
        code->guarded = typeArena.copy(std::vector<Guarded>(code->guarded.begin(), code->guarded.end()));
        code->lines = typeArena.copy(std::vector<Line>(code->lines.begin(), code->lines.end()));
    }
    if (keeps) plain = compiler.words;
    if (!publish(code, compiler.words, compiler.fixes, why)) return nullptr;
    if (stored) codeBytesFromDisk.fetch_add(code->size, std::memory_order_relaxed);
    code->wrapper = method->special == Special::Synthetic || method->isPInvoke();
    method->compiled = code;
    method->code.store(code->start, std::memory_order_release);
    redirect(method, code->start);
    if (keeps) keepCode(plain, compiler.fixes, *code);
    if (whenCompiled && !stored) whenCompiled(compiler, *code);
    return code->start;
}
void (*whenCompiled)(const Compiler&, const Code&);

void* compileFor(Method* method) {
    std::string why;
    if (void* const code = compile(method, &why)) return code;
    note("%s", why.c_str());
    unserved(why);
    const char* const text = kept(why);
    why = {};
    raise("ExecutionEngineException", text);
}

Method* methodAt(void* entry) {
    const u64 pc = u64(uintptr_t(entry));
    if (const Code* const code = findCode(pc)) return u64(uintptr_t(code->start)) == pc ? code->method : nullptr;
    const Guard guard(codeLock);
    const auto found = owners.find(entry);
    return found == owners.end() ? nullptr : found->second;
}

void startCode() {
    pieceAt = pieceReady = sys::codeStart();
    pieceEnd = codeAt = methodReady = pieceAt + PIECES;
    codes = reinterpret_cast<const Code**>(sys::nearEnd() - size_t(MOST_CODES) * sizeof(Code*));
    sys::describeCode(frameAt);
}

} // namespace clr
