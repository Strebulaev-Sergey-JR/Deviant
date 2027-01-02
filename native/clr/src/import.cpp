#include "import.h"
#include "varargs.h"

#include <algorithm>

#include "helpers.h"
#include "icalls.h"
#include "reflection.h"
#include "written.h"
#include "threads.h"

namespace clr {

using namespace il;

const char aliasLength = 0, aliasReferences = 0, aliasTable = 0, aliasBounds = 0;
static const char aliasItems[8] = {};
const void* aliasOf(M mem) {
    // Signed and unsigned items of a size may be the same ones.
    static constexpr u8 same[] = {0, 0, 2, 2, 4, 5, 6, 7};
    return &aliasItems[same[int(mem)]];
}

static K stackKind(const Type* type) { return isPlain(type) ? kindOf(memoryOf(type)) : K::None; }
static bool small(M mem) { return mem < M::I32; }
// IntPtr and UIntPtr where they are as wide as an int32: they stay themselves all the same.
static bool nativeInt(const Type* type) { return K_PTR == K::I32 && !type->byref && (type->el == El::I || type->el == El::U); }
static Op widening(M mem) { return mem == M::I8 ? Op::Sext8 : mem == M::U8 ? Op::Zext8 : mem == M::I16 ? Op::Sext16 : Op::Zext16; }

// ---- Small pieces

Ins* Importer::place(Ins* ins) {
    if (ins->block || !now) return ins;
    for (Ins*& input : ins->in) if (input && !input->block) place(input);
    c.append(now, ins);
    return ins;
}

Ins* Importer::emit(Op op, K kind, Ins* a, Ins* b, Ins* d) { return place(simplify(c, c.make(op, kind, a, b, d))); }

Ins* Importer::symbol(SymKind kind, void* of, i64 plus) {
    Ins* const ins = c.make(Op::Sym, K_PTR);
    ins->sym = kind;
    ins->ref = of;
    ins->imm = plus;
    ins->flags |= NOT_NULL;
    return place(ins);
}

Ins* Importer::slotAddress(Slot* slot, i64 plus) {
    Ins* const ins = c.make(Op::SlotAddr, K_PTR);
    ins->ref = slot;
    ins->imm = plus;
    ins->flags |= NOT_NULL;
    return place(ins);
}

Ins* Importer::offset(Ins* address, i64 by) { return by ? emit(Op::Add, K_PTR, address, number(K_PTR, by)) : address; }

// Moves what is added to an address into the access itself.
static void fold(Ins*& address, i64& by) {
    while (address->op == Op::Add && address->in[1]->op == Op::Const) {
        const i64 sum = by + address->in[1]->imm;
        if (sum < 0 || sum > 0xFFF) return;
        by = sum;
        address = address->in[0];
    }
}

Ins* Importer::load(M mem, Ins* address, i64 by, const void* alias, u8 flags) {
    fold(address, by);
    Ins* const ins = c.make(Op::Load, kindOf(mem), address);
    ins->mem = mem;
    ins->imm = by;
    ins->alias = alias;
    ins->flags = flags;
    if (address->flags & NOT_NULL) ins->flags &= u8(~MAY_BE_NULL);
    return place(ins);
}

void Importer::store(M mem, Ins* address, i64 by, Ins* value, const void* alias, u8 flags) {
    fold(address, by);
    Ins* const ins = c.make(Op::Store, K::None, address, nullptr, value);
    ins->mem = mem;
    ins->imm = by;
    ins->alias = alias;
    ins->flags = flags;
    if (address->flags & NOT_NULL) ins->flags &= u8(~MAY_BE_NULL);
    place(ins);
}

Ins* Importer::compare(Cond cond, Ins* a, Ins* b) {
    Ins* const ins = c.make(Op::Cmp, K::I32, a, b);
    ins->cond = cond;
    return place(simplify(c, ins));
}

void Importer::check(Exit exit, Cond cond, Ins* a, Ins* b) {
    if (a->op == Op::Const && b->op == Op::Const && cond < Cond::FEq && !compareInt(cond, a->kind, a->imm, b->imm)) return;
    Ins* const ins = c.make(Op::Check, K::None, a, b);
    ins->cond = cond;
    ins->exit = exit;
    place(ins);
}

void Importer::nullCheck(Ins* object) {
    if (!(object->flags & NOT_NULL)) place(c.make(Op::NullCheck, K::None, object));
}

Slot* Importer::temporary(Type* type) {
    u32 align;
    const u32 size = sizeOf(type, &align);
    return c.newSlot(size, align, type);
}

Value Importer::loadValue(Type* type, Ins* address, i64 by, const void* alias, u8 flags) {
    if (isPlain(type)) {
        Ins* const ins = load(memoryOf(type), address, by, alias, flags);
        return {ins, type};
    }
    Slot* const slot = temporary(type);
    Ins* const copy = c.make(Op::Copy, K::None, slotAddress(slot), offset(address, by));
    copy->ref = type->cls;
    // A copy of a whole value goes over all that is in it, whose parts are each known by their own
    // names: it says nothing of which, so that nothing known of memory stands across it.
    copy->flags = flags;
    place(copy);
    return {nullptr, type, slot};
}

void Importer::storeValue(Type* type, Ins* address, i64 by, const Value& value, const void* alias, u8 flags) {
    if (isPlain(type)) {
        Ins* const ins = convert(value, type);
        if (isReference(type) && address->op != Op::SlotAddr) {
            fold(address, by);
            Ins* const store = c.make(Op::StoreRef, K::None, address, nullptr, ins);
            store->imm = by;
            store->alias = alias;
            store->flags = flags;
            if (address->flags & NOT_NULL) store->flags &= u8(~MAY_BE_NULL);
            place(store);
            return;
        }
        return store(memoryOf(type), address, by, ins, alias, flags);
    }
    Ins* const from = value.isStruct() ? slotAddress(value.slot) : addressOf(value);
    Ins* const copy = c.make(Op::Copy, K::None, offset(address, by), from);
    copy->ref = type->cls;
    copy->flags = flags;
    place(copy);
}

void Importer::zero(Ins* address, Type* type) {
    if (isPlain(type)) return store(memoryOf(type), address, 0, number(stackKind(type), 0), nullptr, 0);
    Ins* const ins = c.make(Op::Zero, K::None, address);
    ins->ref = type->cls;
    ins->imm = sizeOf(type);
    place(ins);
}

Ins* Importer::addressOf(const Value& value) {
    if (value.isStruct()) return slotAddress(value.slot);
    Slot* const slot = temporary(value.type);
    storeValue(value.type, slotAddress(slot), 0, value, nullptr, 0);
    return slotAddress(slot);
}

Ins* Importer::asKind(Ins* ins, K kind, bool isSigned) {
    if (ins->kind == kind) return ins;
    if (kind == K::I64 && ins->kind == K::I32) return emit(isSigned ? Op::Sext32 : Op::Zext32, kind, ins);
    if (kind == K::I32 && ins->kind == K::I64) return emit(Op::Trunc, kind, ins);
    if (isFloat(kind) && isFloat(ins->kind)) return emit(Op::FToF, kind, ins);
    if (isFloat(kind)) return emit(Op::IntToF, kind, ins);
    return emit(Op::FToInt, kind, ins);
}

Ins* Importer::convert(const Value& value, Type* to) {
    if (value.isStruct()) {
        // A struct that is asked for as a number: an IntPtr of an older library.
        return load(memoryOf(to), slotAddress(value.slot), 0, nullptr, 0);
    }
    return asKind(value.ins, stackKind(to));
}

Block* Importer::fresh(bool cold) {
    Block* const block = c.newBlock();
    if (now) {
        block->region = now->region;
        block->cold = now->cold || cold;
    }
    return block;
}

void Importer::jump(Block* to) {
    if (!now) return;
    c.append(now, c.make(Op::Jump, K::None));
    c.link(now, to);
    now = nullptr;
}

void Importer::branch(Cond cond, Ins* a, Ins* b, Block* yes, Block* no) {
    if (!now) return;
    Ins* const test = compare(cond, a, b);
    if (test->op == Op::Const) return jump(test->imm ? yes : no);
    c.append(now, c.make(Op::Branch, K::None, test));
    c.link(now, yes);
    c.link(now, no);
    now = nullptr;
}

void Importer::unreachable() {
    if (now) c.append(now, c.make(Op::Unreachable, K::None));
    now = nullptr;
}

void Importer::rarely(Cond cond, Ins* a, Ins* b, const std::function<void()>& slow) {
    if (!now) return;
    Block *const aside = fresh(true), *const on = fresh();
    branch(cond, a, b, aside, on);
    now = aside;
    slow();
    if (now) jump(on);
    now = on;
}

Ins* Importer::help(void* function, K ret, std::initializer_list<Ins*> arguments, bool returns) {
    if (!now) return number(ret == K::None ? K::I64 : ret, 0);
    CallInfo* const info = c.newCall();
    info->how = CallInfo::Help;
    info->help = function;
    info->returns = returns;
    Ins* const ins = c.make(Op::Call, ret);
    ins->call = info;
    ins->list = c.newList();
    const auto memoryFor = [](K kind) { return kind == K::I32 ? M::I32 : kind == K::I64 ? M::I64 : kind == K::F32 ? M::F32 : M::F64; };
#if !CLR_X86
    u8 integers = 0, floats = 0;
#endif
    for (Ins* const argument : arguments) {
        ins->list->push_back(place(argument));
        Place at{};
        at.mem = memoryFor(argument->kind);
#if CLR_X86
        // cdecl: each takes its own width, so the kinds are those of the function's parameters.
        at.where = Place::Stack;
        at.offset = info->stack;
        info->stack += u32(alignUp(memorySize(at.mem), 4));
#else
        at.where = isFloat(argument->kind) ? Place::Floating : Place::Integer;
        at.number = isFloat(argument->kind) ? floats++ : integers++;
#endif
        info->places.push_back(at);
    }
    if (ret != K::None) {
        info->results.push_back(ins);
        info->resultPlaces.push_back({isFloat(ret) ? Place::Floating : Place::Integer, 0, CLR_X86 ? memoryFor(ret) : M::I64, 0, 0});
    }
    place(ins);
    if (!returns) {
        now->cold = true;
        unreachable();
    }
    return ins;
}

void Importer::initClass(Class* cls) {
    needMethods(cls);
    if (!cls->cctor || (!c.ahead && cls->init.load() == Init::Done)) return;
    Ins* const ins = c.make(Op::InitClass, K::None);
    ins->ref = cls;
    place(ins);
}

bool Importer::unsupported(const char* text) {
    failed = true;
    why = format("%s: %s", nameOf(level->method).c_str(), text);
    if (level->outer) culprit = level->method;
    return false;
}

void Importer::missingHere() {
    const char* const text = kept(missing());
    const bool type = strstr(text, "type") || strstr(text, "assembly") || strstr(text, "parent");
    const bool field = strstr(text, "the field");
    helper(help::raiseMissing, K::None, {symbol(SymKind::Words, const_cast<char*>("System")),
        symbol(SymKind::Words, const_cast<char*>(field ? "MissingFieldException" : type ? "TypeLoadException" : "MissingMethodException")), symbol(SymKind::Words, const_cast<char*>(text))}, false);
}

Value Importer::pop() {
    if (stack.empty()) {
        if (!failed) unsupported("its stack is empty where something is needed");
        return {number(K::I32, 0), &known.i4->type};
    }
    const Value value = stack.back();
    stack.pop_back();
    return value;
}

// ---- The whole method

bool Compiler::import() {
    std::set<Method*> notInlined;
    for (;;) {
        Importer importer(*this);
        importer.notInlined = notInlined;
        if (importer.run()) return true;
        if (!importer.culprit || !notInlined.insert(importer.culprit).second) {
            failure = importer.why;
            return false;
        }
        for (auto* block : blocks) delete block;
        for (auto* handler : handlers) delete handler;
        for (auto* slot : slots) delete slot;
        blocks.clear();
        handlers.clear();
        slots.clear();
        regions.clear();
        usesStack = false;
        next = 1;
    }
}

bool Importer::run() {
    Level root{};
    root.method = c.method;
    c.shape = shapeOf(c.method);
    if (c.method->signature()->convention == 0xFF) {
        now = c.newBlock();
        level = &root;
        missingHere();
        return true;
    }
    Method* const method = root.method;
    const bool made = (method->special != Special::None && method->special != Special::Written) || method->isInternal() || method->isPInvoke();
    if (made) {
        root.image = method->cls->image;
        root.context = contextOf(method);
    } else if (!prepare(root)) {
        return false;
    }
    level = &root;
    now = c.newBlock();
    if (!made) regionsOf(root);

    // What comes in through registers and the stack.
    const Shape& shape = *c.shape;
    Sig* const sig = root.method->signature();
    for (size_t n = 0; n < shape.arguments.size(); n++) {
        const Passed& passed = shape.arguments[n];
        Argument argument;
        argument.type = passed.type;
        std::vector<Ins*> parts;
        for (int k = 0; k < passed.count; k++) {
            const Place& at = passed.parts[k];
            Ins* const part = c.make(Op::Param, passed.how == Passed::Address || passed.how == Passed::Inline ? K_PTR : kindOf(at.mem));
            part->ref = const_cast<Place*>(&at);
            c.append(now, part);
            parts.push_back(part);
        }
        if (passed.how == Passed::Plain) {
            Ins* value = parts[0];
            if (small(passed.parts[0].mem)) value = emit(widening(passed.parts[0].mem), K::I32, value);
            if (n == 0 && sig->hasThis) value->flags |= NOT_NULL;
            argument.value = {value, passed.type};
        } else {
            argument.slot = temporary(passed.type);
            if (passed.how == Passed::Address || passed.how == Passed::Inline) {
                Ins* const copy = c.make(Op::Copy, K::None, slotAddress(argument.slot), parts[0]);
                copy->ref = passed.type->cls;
                place(copy);
            } else {
                for (int k = 0; k < passed.count; k++) store(passed.parts[k].mem, slotAddress(argument.slot), passed.parts[k].from, parts[size_t(k)], nullptr, 0);
            }
            argument.value = {nullptr, passed.type, argument.slot};
        }
        root.arguments.push_back(argument);
    }
    if (shape.result.how == Passed::Address) {
        Ins* const where = c.make(Op::Param, K_PTR);
#if CLR_X86
        where->ref = const_cast<Place*>(&shape.result.parts[0]);
#else
        static Place eight{Place::Integer, 8, M::I64, 0, 0};
        where->ref = &eight;
#endif
        c.append(now, where);
        root.answer = {where, sig->ret};
    }
    Class* const cls = root.method->cls;
    if ((root.method->isStatic() || root.method->isCtor() || cls->valueType) && !(cls->flags & flag::BEFORE_FIELD_INIT) && !root.method->isCctor() && !(root.written && root.written->ownCode)) initClass(cls);
    if (root.method->impl & flag::SYNCHRONIZED) {
        root.monitor = c.newSlot(8, 8);
        root.monitor->exposed = true;
        Ins* const object = root.method->isStatic() ? symbol(SymKind::TypeObject, cls) : root.arguments[0].value.ins;
        store(M_PTR, slotAddress(root.monitor), 0, object, nullptr, 0);
        helper(help::lock, K::None, {object});
    }
    if (made ? !importMade(root) : !importBody(root)) return false;
    // Where a finally block goes on is known once all of them are done.
    for (Handler* const handler : c.handlers) {
        if (!handler->leave) continue;
        for (Block* const block : c.blocks) {
            const Ins* const last = block->last;
            if (last && last->op == Op::CallFinally && last->ref == handler) c.link(handler->leave, static_cast<Block*>(const_cast<void*>(last->alias)));
        }
    }
    for (Block* const block : c.blocks) if (!block->last || !isEnd(block->last)) c.append(block, c.make(Op::Unreachable, K::None));
    return !failed;
}

Class* Importer::classFor(const Level& in, u32 token) {
    if (!in.written) return classFromToken(in.image, token, in.context);
    Object* const object = in.written->object(token);
    return object ? typeFrom(object)->cls : nullptr;
}
Method* Importer::methodFor(const Level& in, u32 token) { return in.written ? methodFrom(in.written->object(token)) : methodFromToken(in.image, token, in.context); }
Field* Importer::fieldFor(const Level& in, u32 token) { return in.written ? fieldFrom(in.written->object(token)) : fieldFromToken(in.image, token, in.context); }

bool Importer::prepare(Level& own) {
    Method* const method = own.method;
    own.image = method->cls->image;
    own.context = contextOf(method);
    level = level ? level : &own;
    if ((own.written = writtenOf(method))) {
        own.body.code = own.written->code.data();
        own.body.size = u32(own.written->code.size());
        own.body.clauses = own.written->clauses;
        own.localTypes = own.written->locals;
        for (Type* const type : own.localTypes) if (type->cls->valueType) needLayout(type->cls);
    } else if (!method->rva || !own.image->body(method->rva, own.body)) {
        failed = true;
        why = nameOf(method) + " has no code";
        return false;
    }
    if (own.body.locals) {
        const u32 row = own.body.locals & 0xFFFFFF;
        const Blob blob = own.image->blob(STAND_ALONE_SIG, row, 0);
        Reader reader{blob.data, blob.data + blob.size};
        const Guard guard(typeLock);
        if (reader.byte() == 7) {
            for (u32 count = reader.number(); count; count--) {
                Type* type = readType(own.image, reader, own.context);
                if (type && !type->byref && type->cls->valueType && !needLayout(type->cls)) type = nullptr;
                if (!type) {
                    // Told by the program when it gets here, as a type that is missing.
                    own.localTypes.push_back(nullptr);
                    continue;
                }
                own.localTypes.push_back(type);
            }
        }
    }
    const auto mark = [&](u32 at) { own.points[at]; };
    mark(0);
    Instruction ins;
    for (u32 at = 0; at < own.body.size; at = ins.next) {
        if (!read(own.body.code, own.body.size, at, ins)) {
            failed = true;
            why = nameOf(method) + " has code nobody can read";
            return false;
        }
        const u16 op = ins.op;
        if ((op >= BR_S && op <= BLT_UN) || op == LEAVE || op == LEAVE_S) {
            mark(u32(ins.number));
            mark(ins.next);
        } else if (op == SWITCH) {
            u32 count;
            memcpy(&count, ins.table, 4);
            for (u32 n = 0; n < count; n++) {
                i32 by;
                memcpy(&by, ins.table + 4 + n * 4, 4);
                mark(u32(i64(ins.next) + by));
            }
            mark(ins.next);
        } else if (op == RET || op == THROW || op == RETHROW || op == ENDFINALLY || op == ENDFILTER || op == JMP) {
            mark(ins.next);
        }
    }
    for (const Clause& clause : own.body.clauses) {
        mark(clause.tryStart);
        mark(clause.tryEnd);
        mark(clause.handlerStart);
        mark(clause.handlerEnd);
        if (clause.kind == CLAUSE_FILTER) mark(clause.filterOrToken);
    }
    return true;
}

void Importer::regionsOf(Level& own) {
    std::vector<Clause> clauses = own.body.clauses;
    // A synchronized method lets go of its object however it ends.
    if (own.method->impl & flag::SYNCHRONIZED) clauses.push_back({CLAUSE_FAULT, 0, own.body.size, own.body.size, own.body.size + 1, 0});
    for (const Clause& clause : clauses) {
        auto* const handler = new Handler();
        handler->clause = clause;
        if (clause.kind == CLAUSE_CATCH) {
            handler->type = classFor(own, clause.filterOrToken);
            if (handler->type) needTable(handler->type);
        }
        c.handlers.push_back(handler);
        bool seen = false;
        for (const Region& region : c.regions) seen |= region.start == clause.tryStart && region.end == clause.tryEnd;
        if (!seen) {
            Region region;
            region.start = clause.tryStart;
            region.end = clause.tryEnd;
            c.regions.push_back(region);
        }
    }
    std::stable_sort(c.regions.begin(), c.regions.end(), [](const Region& a, const Region& b) { return a.start != b.start ? a.start < b.start : a.end > b.end; });
    for (size_t n = 0; n < c.regions.size(); n++) {
        Region& region = c.regions[n];
        for (size_t k = 0; k < n; k++) if (c.regions[k].start <= region.start && c.regions[k].end >= region.end) region.parent = i32(k);
        for (size_t k = 0; k < clauses.size(); k++) if (clauses[k].tryStart == region.start && clauses[k].tryEnd == region.end) region.clauses.push_back(int(k));
    }
    for (Region& region : c.regions) {
        region.enter = c.newBlock();
        region.enter->region = region.parent;
        c.append(region.enter, c.make(Op::EnterTry, K::None));
    }
    for (size_t n = 0; n < c.handlers.size(); n++) {
        Handler* const handler = c.handlers[n];
        const auto entry = [&](u32 at, bool filter) {
            Block* const block = c.newBlock();
            block->region = regionAt(at);
            block->handler = i32(n);
            block->isFilter = filter;
            block->cold = handler->clause.kind != CLAUSE_FINALLY;
            return block;
        };
        handler->entry = entry(handler->clause.handlerStart, false);
        if (handler->clause.kind == CLAUSE_FILTER) handler->filter = entry(handler->clause.filterOrToken, true);
        handler->back = c.newSlot(8, 8);
        handler->back->exposed = true;
        handler->exception = c.newSlot(8, 8, &known.object->type);
    }
}

i32 Importer::regionAt(u32 at) const {
    i32 found = -1;
    for (size_t n = 0; n < c.regions.size(); n++) if (c.regions[n].start <= at && at < c.regions[n].end) found = i32(n);
    return found;
}

Block* Importer::blockFor(u32 target, u32 from) {
    Point& point = level->points[target];
    if (!point.block) {
        Block* const kept = now;
        now = nullptr;
        point.block = c.newBlock();
        now = kept;
        point.block->region = level->outer ? level->region : regionAt(target);
        if (level->outer) point.block->cold = level->leave->cold;
    }
    if (!point.known) {
        point.known = true;
        level->waiting.push_back(target);
    }
    if (level->outer) return point.block;
    Block* to = point.block;
    for (size_t n = c.regions.size(); n-- > 0;) {
        Region& region = c.regions[n];
        if (region.start != target || (region.start <= from && from < region.end)) continue;
        if (region.enter->after.empty()) {
            c.link(region.enter, to);
            importHandlers(i32(n));
        }
        to = region.enter;
    }
    return to;
}

// The handlers of a stretch are reached as soon as the stretch is.
void Importer::importHandlers(i32 number) {
    Block* const kept = now;
    const std::vector<Value> before = stack;
    for (const int index : c.regions[size_t(number)].clauses) {
        Handler* const handler = c.handlers[size_t(index)];
        const auto begin = [&](Block* block, u32 at, bool hasException) {
            now = block;
            Ins* const entry = c.make(Op::HandlerEntry, hasException ? K_PTR : K::None);
            entry->ref = handler;
            entry->flags = hasException ? NOT_NULL : 0;
            c.append(now, entry);
            stack.clear();
            if (hasException) {
                store(M_PTR, slotAddress(handler->exception), 0, entry, nullptr, 0);
                push(entry, handler->type ? &handler->type->type : &known.object->type);
            }
            if (at >= level->body.size) {  // of a synchronized method
                helper(help::unlock, K::None, {load(M_PTR, slotAddress(level->monitor), 0, nullptr, 0)});
                handler->leave = now;
                c.append(now, c.make(Op::EndFinally, K::None));
                now->last->ref = handler;
                now = nullptr;
                return;
            }
            enter(at, ~0u);
        };
        if (handler->filter) {
            c.link(c.regions[size_t(number)].enter, handler->filter);
            begin(handler->filter, handler->clause.filterOrToken, true);
        }
        c.link(c.regions[size_t(number)].enter, handler->entry);
        begin(handler->entry, handler->clause.handlerStart, handler->clause.kind == CLAUSE_CATCH || handler->clause.kind == CLAUSE_FILTER);
    }
    now = kept;
    stack = before;
}

void Importer::leaveStack(Point& point) {
    if (point.stack.empty() && !stack.empty() && !point.done) {
        for (const Value& value : stack) {
            Type* type = value.type;
            // Numbers are kept as wide as they are on the stack.
            if (!value.isStruct() && !isReference(type) && !type->byref && type->el != El::Ptr) {
                type = value.ins->kind == K::I32 ? (nativeInt(type) ? type : &known.i4->type) : value.ins->kind == K::I64 ? (type->el == El::I || type->el == El::U ? type : &known.i8->type) : value.ins->kind == K::F32 ? &known.r4->type : &known.r8->type;
            }
            point.stack.push_back({temporary(type), type});
        }
    }
    if (point.stack.size() != stack.size()) { unsupported("two ways lead to one place with different stacks"); return; }
    for (size_t n = 0; n < stack.size(); n++) {
        Entry& entry = point.stack[n];
        const Value& value = stack[n];
        if (!value.isStruct() && value.type != entry.type && isReference(entry.type) && isReference(value.type) && !assignable(value.type->cls, entry.type->cls)) {
            // On a way back what follows has been read already.
            if (point.done) { unsupported("a way back brings something else"); return; }
            entry.type = assignable(entry.type->cls, value.type->cls) ? value.type : &known.object->type;
        }
        storeValue(entry.type, slotAddress(entry.slot), 0, value, nullptr, 0);
    }
}

void Importer::enter(u32 target, u32 from) {
    if (!now) return;
    if (target >= level->body.size) { unsupported("its code goes on behind its end"); now = nullptr; return; }
    Block* const to = blockFor(target, from);
    leaveStack(level->points[target]);
    jump(to);
}

bool Importer::importBody(Level& own) {
    Level* const outer = level;
    level = &own;
    std::vector<Value> kept;
    kept.swap(stack);
    const auto done = [&](bool good) {
        kept.swap(stack);
        level = outer;
        return good;
    };
    for (Type* const type : own.localTypes) {
        if (!type) { missingHere(); return done(true); }
        Slot* const slot = temporary(type);
        own.locals.push_back(slot);
        zero(slotAddress(slot), type);
    }
    // Arguments that are written to, or whose address is taken, get a place in memory.
    std::set<i64> written;
    Instruction ins;
    for (u32 at = 0; at < own.body.size && read(own.body.code, own.body.size, at, ins); at = ins.next)
        if (ins.op == STARG_S || ins.op == STARG || ins.op == LDARGA_S || ins.op == LDARGA) written.insert(ins.number);
        // A method that may call itself at its end gets all its arguments anew then.
        else if (ins.op == TAIL) for (size_t n = 0; n < own.arguments.size(); n++) written.insert(i64(n));
    for (const i64 number : written) {
        if (size_t(number) >= own.arguments.size()) return done(unsupported("an argument that is not there"));
        Argument& argument = own.arguments[size_t(number)];
        if (argument.slot) continue;
        argument.slot = temporary(argument.type);
        storeValue(argument.type, slotAddress(argument.slot), 0, argument.value, nullptr, 0);
    }
    if (own.method->signature()->varargs && !own.outer) {
        own.variable = c.newSlot(8, 8);
        own.variable->exposed = true;
        store(M_PTR, slotAddress(own.variable), 0, helper(takeVariables, K_PTR, {}), nullptr, 0);
    }
    enter(0, ~0u);
    while (!own.waiting.empty() && !failed) {
        const auto next = std::min_element(own.waiting.begin(), own.waiting.end());
        const u32 at = *next;
        own.waiting.erase(next);
        importPoint(at);
    }
    return done(!failed);
}

void Importer::importPoint(u32 at) {
    Point& point = level->points[at];
    if (point.done) return;
    point.done = true;
    now = point.block;
    stack.clear();
    for (const Entry& entry : point.stack) push(loadValue(entry.type, slotAddress(entry.slot), 0, nullptr, 0));
    Instruction ins, next;
    for (;;) {
        c.il = level->outer ? c.il : i32(at);
        if (!read(level->body.code, level->body.size, at, ins)) { unsupported("its code goes on behind its end"); return; }
        const bool follows = read(level->body.code, level->body.size, ins.next, next) && !level->points.count(ins.next);
        if (!one(ins, follows ? &next : nullptr) || failed) return;
        if (!now) return;
        at = ins.next;
        if (level->points.count(at)) return enter(at, ins.at);
    }
}

void Importer::importReturn(u32) {
    Type* const ret = level->method->signature()->ret;
    const bool gives = ret->el != El::Void;
    Value value;
    if (gives) value = pop();
    if (level->outer) {
        if (gives) storeValue(ret, slotAddress(level->result), 0, value, nullptr, 0);
        return jump(level->leave);
    }
    if (level->monitor) {
        if (gives && !value.isStruct()) value.ins = convert(value, ret);
        helper(help::unlock, K::None, {load(M_PTR, slotAddress(level->monitor), 0, nullptr, 0)});
    }
    Ins* const end = c.make(Op::Return, K::None);
    end->list = c.newList();
    end->call = c.newCall();
    const Passed& passed = c.shape->result;
    if (gives && passed.how == Passed::Plain) {
        end->list->push_back(convert(value, ret));
        end->call->places.push_back(passed.parts[0]);
    } else if (gives && passed.how == Passed::Parts) {
        Ins* const from = addressOf(value);
        for (int n = 0; n < passed.count; n++) {
            end->list->push_back(load(passed.parts[n].mem, from, passed.parts[n].from, nullptr, 0));
            end->call->places.push_back(passed.parts[n]);
        }
    } else if (gives) {
        storeValue(ret, level->answer.ins, 0, value, nullptr, 0);
    }
    c.append(now, end);
    now = nullptr;
}

void Importer::importLeave(u32 at, u32 target) {
    stack.clear();
    if (!level->outer) {
        for (Handler* const handler : c.handlers) {
            const Clause& clause = handler->clause;
            if (clause.kind > CLAUSE_FILTER || !(clause.handlerStart <= at && at < clause.handlerEnd) || (clause.handlerStart <= target && target < clause.handlerEnd)) continue;
            helper(checkEndingAgain, K::None, {});
            break;
        }
        for (Handler* const handler : c.handlers) {
            const Clause& clause = handler->clause;
            if (clause.kind != CLAUSE_FINALLY || !(clause.tryStart <= at && at < clause.tryEnd) || (clause.tryStart <= target && target < clause.tryEnd)) continue;
            Block* const on = fresh();
            const i32 region = regionAt(clause.tryStart);
            for (i32 n = region; n >= 0; n = c.regions[size_t(n)].parent) if (c.regions[size_t(n)].start == clause.tryStart && c.regions[size_t(n)].end == clause.tryEnd) { on->region = c.regions[size_t(n)].parent; break; }
            Ins* const call = c.make(Op::CallFinally, K::None);
            call->ref = handler;
            call->alias = on;
            c.append(now, call);
            c.link(now, handler->entry);
            now = on;
        }
        // Out of a finally or fault block the only way is its end. HarmonyX writes a leave there when
        // it copies a method with a fault block, an iterator's: the engine runs that block while an
        // exception is on its way, and the exception has to go on from it.
        for (Handler* const handler : c.handlers) {
            const Clause& clause = handler->clause;
            if ((clause.kind != CLAUSE_FINALLY && clause.kind != CLAUSE_FAULT) || !(clause.handlerStart <= at && at < clause.handlerEnd) || (clause.handlerStart <= target && target < clause.handlerEnd)) continue;
            return endHandler(handler);
        }
    }
    enter(target, at);
}

void Importer::endHandler(Handler* handler) {
    if (!handler->leave) {
        handler->leave = fresh();
        Ins* const end = c.make(Op::EndFinally, K::None);
        end->ref = handler;
        c.append(handler->leave, end);
    }
    stack.clear();
    jump(handler->leave);
}

// ---- One instruction

bool Importer::one(const Instruction& ins, const Instruction* next) {
    Level& own = *level;
    const u16 op = ins.op;
    const auto access = [&] { const u8 flags = u8(MAY_BE_NULL | ordered); ordered = 0; return flags; };
    const auto classAt = [&](i64 token) -> Class* {
        Class* const cls = classFor(own, u32(token));
        if (!cls || !needLayout(cls)) { missingHere(); return nullptr; }
        return cls;
    };
    const auto argument = [&](i64 number) {
        if (size_t(number) >= own.arguments.size()) { unsupported("an argument that is not there"); return; }
        const Argument& from = own.arguments[size_t(number)];
        const bool field = next && next->op == LDFLD;
        if (from.slot && !isPlain(from.type) && field) return push(slotAddress(from.slot), &from.type->cls->byref);
        if (from.slot) return push(loadValue(from.type, slotAddress(from.slot), 0, nullptr, 0));
        push(from.value);
    };
    const auto local = [&](i64 number) {
        if (size_t(number) >= own.locals.size()) { unsupported("a variable that is not there"); return; }
        Type* const type = own.localTypes[size_t(number)];
        if (!isPlain(type) && next && next->op == LDFLD) return push(slotAddress(own.locals[size_t(number)]), &type->cls->byref);
        push(loadValue(type, slotAddress(own.locals[size_t(number)]), 0, nullptr, 0));
    };
    const auto setLocal = [&](i64 number) {
        if (size_t(number) >= own.locals.size()) { unsupported("a variable that is not there"); return; }
        storeValue(own.localTypes[size_t(number)], slotAddress(own.locals[size_t(number)]), 0, pop(), nullptr, 0);
    };
    const auto loadIndirect = [&](Type* type) {
        const Value from = pop();
        push(loadValue(type, asKind(from.isStruct() ? convert(from, &known.i->type) : from.ins, K_PTR, false), 0, nullptr, access()));
    };
    const auto storeIndirect = [&](Type* type) {
        const Value value = pop();
        const Value to = pop();
        storeValue(type, asKind(to.isStruct() ? convert(to, &known.i->type) : to.ins, K_PTR, false), 0, value, nullptr, access());
    };

    if (op >= LDARG_0 && op <= LDARG_3) argument(op - LDARG_0);
    else if (op >= LDLOC_0 && op <= LDLOC_3) local(op - LDLOC_0);
    else if (op >= STLOC_0 && op <= STLOC_3) setLocal(op - STLOC_0);
    else if (op >= LDC_I4_M1 && op <= LDC_I4_8) push(number(K::I32, op - LDC_I4_0), &known.i4->type);
    else if ((op >= BR_S && op <= BLT_UN_S) || (op >= BR && op <= BLT_UN)) conditional(op, ins.at, u32(ins.number), ins.next);
    else if ((op >= CONV_I1 && op <= CONV_U8) || op == CONV_R_UN || (op >= CONV_OVF_I1_UN && op <= CONV_OVF_U_UN) || (op >= CONV_OVF_I1 && op <= CONV_OVF_U8) ||
             (op >= CONV_U2 && op <= CONV_OVF_U) || op == CONV_U) conversion(op);
    else if ((op >= ADD && op <= XOR) || (op >= ADD_OVF && op <= SUB_OVF_UN)) binary(op);
    else if (op >= SHL && op <= SHR_UN) shift(op);
    else switch (op) {
        case NOP: case BREAK: break;
        case LDARG_S: case LDARG: argument(ins.number); break;
        case LDARGA_S: case LDARGA: push(slotAddress(own.arguments[size_t(ins.number)].slot), &own.arguments[size_t(ins.number)].type->cls->byref); break;
        case STARG_S: case STARG: storeValue(own.arguments[size_t(ins.number)].type, slotAddress(own.arguments[size_t(ins.number)].slot), 0, pop(), nullptr, 0); break;
        case LDLOC_S: case LDLOC: local(ins.number); break;
        case LDLOCA_S: case LDLOCA:
            if (size_t(ins.number) >= own.locals.size()) return unsupported("a variable that is not there");
            push(slotAddress(own.locals[size_t(ins.number)]), &own.localTypes[size_t(ins.number)]->cls->byref);
            break;
        case STLOC_S: case STLOC: setLocal(ins.number); break;
        case LDNULL: push(number(K_PTR, 0), &known.object->type); break;
        case LDC_I4_S: case LDC_I4: push(number(K::I32, ins.number), &known.i4->type); break;
        case LDC_I8: push(number(K::I64, ins.number), &known.i8->type); break;
        case LDC_R4: push(number(K::F32, ins.number), &known.r4->type); break;
        case LDC_R8: push(number(K::F64, ins.number), &known.r8->type); break;
        case DUP: {
            const Value value = pop();
            push(value);
            push(value.isStruct() ? loadValue(value.type, slotAddress(value.slot), 0, nullptr, 0) : value);
            break;
        }
        case POP: pop(); break;
        case CALL: case CALLVIRT: {
            Class* const with = constrained;
            constrained = nullptr;
            const bool atEnd = tailed;
            tailed = false;
            if (atEnd && op == CALL && !with && tailToItself(u32(ins.number), ins.at)) break;
            importCall(u32(ins.number), op, with, ins.at);
            break;
        }
        case CALLI: tailed = false; importPointerCall(u32(ins.number)); break;
        case NEWOBJ: importNew(u32(ins.number)); break;
        case RET: importReturn(ins.at); return true;
        case SWITCH: {
            u32 count;
            memcpy(&count, ins.table, 4);
            Ins* const which = asKind(pop().ins, K::I32);
            Block* const from = now;
            std::vector<Block*> targets;
            std::vector<u32> places;
            for (u32 n = 0; n < count; n++) {
                i32 by;
                memcpy(&by, ins.table + 4 + n * 4, 4);
                places.push_back(u32(i64(ins.next) + by));
            }
            places.push_back(ins.next);
            for (const u32 to : places) {
                if (to >= own.body.size) return unsupported("its code goes on behind its end");
                targets.push_back(blockFor(to, ins.at));
                now = from;
                leaveStack(own.points[to]);
            }
            Ins* const end = c.make(Op::Switch, K::None, which);
            end->imm = count;
            c.append(now, end);
            for (Block* const to : targets) {
                if (std::find(from->after.begin(), from->after.end(), to) == from->after.end()) { c.link(from, to); continue; }
                // One edge for each case, so that they can be told apart.
                now = from;
                Block* const between = fresh();
                c.link(from, between);
                now = between;
                jump(to);
            }
            now = nullptr;
            return true;
        }
        case LDIND_I1: loadIndirect(&known.i1->type); break;
        case LDIND_U1: loadIndirect(&known.u1->type); break;
        case LDIND_I2: loadIndirect(&known.i2->type); break;
        case LDIND_U2: loadIndirect(&known.u2->type); break;
        case LDIND_I4: loadIndirect(&known.i4->type); break;
        case LDIND_U4: loadIndirect(&known.u4->type); break;
        case LDIND_I8: loadIndirect(&known.i8->type); break;
        case LDIND_I: loadIndirect(&known.i->type); break;
        case LDIND_R4: loadIndirect(&known.r4->type); break;
        case LDIND_R8: loadIndirect(&known.r8->type); break;
        case LDIND_REF: {
            Type* const type = stack.empty() ? &known.object->type : stack.back().type;
            loadIndirect(type->byref && isReference(&type->cls->type) ? &type->cls->type : &known.object->type);
            break;
        }
        case STIND_REF: storeIndirect(&known.object->type); break;
        case STIND_I1: storeIndirect(&known.i1->type); break;
        case STIND_I2: storeIndirect(&known.i2->type); break;
        case STIND_I4: storeIndirect(&known.i4->type); break;
        case STIND_I8: storeIndirect(&known.i8->type); break;
        case STIND_I: storeIndirect(&known.i->type); break;
        case STIND_R4: storeIndirect(&known.r4->type); break;
        case STIND_R8: storeIndirect(&known.r8->type); break;
        case NEG: {
            const Value value = pop();
            push(emit(isFloat(value.ins->kind) ? Op::FNeg : Op::Neg, value.ins->kind, value.ins), value.type);
            break;
        }
        case NOT: { const Value value = pop(); push(emit(Op::Not, value.ins->kind, value.ins), value.type); break; }
        case CEQ: case CGT: case CGT_UN: case CLT: case CLT_UN: {
            Ins *b = pop().ins, *a = pop().ins;
            if (!a || !b) return unsupported("structs are compared");
            const K kind = std::max(a->kind, b->kind);
            a = asKind(a, kind);
            b = asKind(b, kind);
            const bool real = isFloat(kind);
            const Cond cond = op == CEQ ? (real ? Cond::FEq : Cond::Eq) : op == CGT ? (real ? Cond::FGt : Cond::Gt) : op == CGT_UN ? (real ? Cond::FGtU : Cond::GtU) : op == CLT ? (real ? Cond::FLt : Cond::Lt) : (real ? Cond::FLtU : Cond::LtU);
            push(compare(cond, a, b), &known.i4->type);
            break;
        }
        case CPOBJ: {
            Class* const cls = classAt(ins.number);
            if (!cls) return true;
            const Value from = pop(), to = pop();
            storeValue(&cls->type, to.ins, 0, loadValue(&cls->type, from.ins, 0, nullptr, MAY_BE_NULL), nullptr, MAY_BE_NULL);
            break;
        }
        case LDOBJ: if (Class* const cls = classAt(ins.number)) loadIndirect(&cls->type); break;
        case STOBJ: if (Class* const cls = classAt(ins.number)) storeIndirect(&cls->type); break;
        case INITOBJ: {
            Class* const cls = classAt(ins.number);
            if (!cls) return true;
            Ins* const to = pop().ins;
            if (isPlain(&cls->type)) storeValue(&cls->type, to, 0, {number(stackKind(&cls->type), 0), &cls->type}, nullptr, MAY_BE_NULL);
            else zero(to, &cls->type);
            break;
        }
        case LDSTR: {
            if (own.written) {
                Ins* const text = number(K_PTR, i64(uintptr_t(own.written->object(u32(ins.number)))));
                push(text, &known.string->type);
                break;
            }
            // The text itself is made when the code is, or is loaded.
            Ins* const text = symbol(SymKind::Text, own.image, i64(ins.number & 0xFFFFFF));
            text->exact = known.string;
            push(text, &known.string->type);
            break;
        }
        case CASTCLASS: if (Class* const cls = classAt(ins.number)) castTo(cls, false); break;
        case ISINST: if (Class* const cls = classAt(ins.number)) castTo(cls, true); break;
        case UNBOX: if (Class* const cls = classAt(ins.number)) { Ins* const at = unboxAddress(pop(), cls); push(at, &cls->byref); } break;
        case UNBOX_ANY: if (Class* const cls = classAt(ins.number)) unboxAny(cls); break;
        case BOX: {
            Class* const cls = classAt(ins.number);
            if (!cls) return true;
            // Asking whether a value is there: generic code does that with everything.
            if (cls->valueType && !cls->nullable && next && (next->op == BRTRUE || next->op == BRTRUE_S || next->op == BRFALSE || next->op == BRFALSE_S)) {
                pop();
                push(number(K::I32, 1), &known.i4->type);
                break;
            }
            importBox(cls);
            break;
        }
        case THROW: {
            const Value value = pop();
            helper(help::raise, K::None, {value.ins}, false);
            return true;
        }
        case RETHROW: {
            Handler* inner = nullptr;
            for (Handler* const handler : c.handlers) if (!inner && handler->clause.handlerStart <= ins.at && ins.at < handler->clause.handlerEnd && handler->clause.kind != CLAUSE_FINALLY && handler->clause.kind != CLAUSE_FAULT) inner = handler;
            if (!inner || own.outer) return unsupported("rethrow outside of a handler");
            helper(help::raiseAgain, K::None, {load(M_PTR, slotAddress(inner->exception), 0, nullptr, 0)}, false);
            return true;
        }
        case LDFLD: case LDFLDA: loadField(u32(ins.number), op == LDFLDA); ordered = 0; break;
        case STFLD: storeField(u32(ins.number)); ordered = 0; break;
        case LDSFLD: case LDSFLDA: case STSFLD: staticField(u32(ins.number), op); ordered = 0; break;
        case NEWARR: {
            Class* const element = classAt(ins.number);
            if (!element) return true;
            Class* const cls = arrayOf(element);
            needLayout(cls);
            Ins* const array = helper(help::makeArray, K_PTR, {symbol(SymKind::ClassPtr, cls), asKind(pop().ins, K::I64)});
            array->flags |= NOT_NULL;
            array->exact = cls;
            push(array, &cls->type);
            break;
        }
        case LDLEN: push(load(M::I32, pop().ins, ARRAY_LENGTH, &aliasLength, MAY_BE_NULL), &known.i4->type); break;
        case LDELEMA: {
            const bool trusted = readOnly;
            readOnly = false;
            Class* const cls = classAt(ins.number);
            if (!cls) return true;
            if (!trusted && isReference(&cls->type) && !(cls->flags & flag::SEALED_TYPE)) helper(help::checkArray, K::None, {stack[stack.size() - 2].ins, symbol(SymKind::ClassPtr, cls)});
            elementPointer(cls);
            break;
        }
        case LDELEM_I1: loadElement(&known.i1->type, M::I8); break;
        case LDELEM_U1: loadElement(&known.u1->type, M::U8); break;
        case LDELEM_I2: loadElement(&known.i2->type, M::I16); break;
        case LDELEM_U2: loadElement(&known.u2->type, M::U16); break;
        case LDELEM_I4: loadElement(&known.i4->type, M::I32); break;
        case LDELEM_U4: loadElement(&known.u4->type, M::I32); break;
        case LDELEM_I8: loadElement(&known.i8->type, M::I64); break;
        case LDELEM_I: loadElement(&known.i->type, M_PTR); break;
        case LDELEM_R4: loadElement(&known.r4->type, M::F32); break;
        case LDELEM_R8: loadElement(&known.r8->type, M::F64); break;
        case LDELEM_REF: {
            Type* const array = stack.size() > 1 ? stack[stack.size() - 2].type : nullptr;
            loadElement(array && array->el == El::SzArray && isReference(&array->cls->element->type) ? &array->cls->element->type : &known.object->type, M_PTR);
            break;
        }
        case LDELEM: if (Class* const cls = classAt(ins.number)) loadElement(&cls->type, isPlain(&cls->type) ? memoryOf(&cls->type) : M::I64); break;
        case STELEM_I1: storeElement(&known.i1->type, M::I8); break;
        case STELEM_I2: storeElement(&known.i2->type, M::I16); break;
        case STELEM_I4: storeElement(&known.i4->type, M::I32); break;
        case STELEM_I8: storeElement(&known.i8->type, M::I64); break;
        case STELEM_I: storeElement(&known.i->type, M_PTR); break;
        case STELEM_R4: storeElement(&known.r4->type, M::F32); break;
        case STELEM_R8: storeElement(&known.r8->type, M::F64); break;
        case STELEM_REF: storeElement(&known.object->type, M_PTR); break;
        case STELEM: if (Class* const cls = classAt(ins.number)) storeElement(&cls->type, isPlain(&cls->type) ? memoryOf(&cls->type) : M::I64); break;
        case CKFINITE: {
            const Value value = pop();
            Ins* const number64 = asKind(value.ins, K::F64);
            check(Exit::Overflow, Cond::FNe, emit(Op::FSub, K::F64, number64, number64), number(K::F64, 0));
            push(value);
            break;
        }
        case LDTOKEN: token(u32(ins.number)); break;
        case ENDFINALLY: {
            Handler* inner = nullptr;
            for (Handler* const handler : c.handlers) if (!inner && handler->clause.handlerStart <= ins.at && ins.at < handler->clause.handlerEnd) inner = handler;
            if (!inner || own.outer) return unsupported("endfinally outside of a handler");
            endHandler(inner);
            return true;
        }
        case ENDFILTER: {
            Handler* inner = nullptr;
            for (Handler* const handler : c.handlers) if (handler->filter && handler->clause.filterOrToken <= ins.at && ins.at < handler->clause.handlerStart) inner = handler;
            if (!inner) return unsupported("endfilter outside of a filter");
            Ins* const end = c.make(Op::EndFilter, K::None, pop().ins);
            end->ref = inner;
            c.append(now, end);
            now = nullptr;
            return true;
        }
        case LEAVE: case LEAVE_S: importLeave(ins.at, u32(ins.number)); return true;
        case LDFTN: {
            Class* const with = constrained;
            constrained = nullptr;
            Method* method = methodFor(own, u32(ins.number));
            if (!method) { missingHere(); return true; }
            // The address of a static method of an interface, for the type in front of it.
            if (with && method->isStatic() && method->isVirtual() && method->cls->isInterface()) {
                if (Method* const target = staticTarget(with, method)) method = target;
            }
            Value value{symbol(SymKind::Entry, method), &known.i->type};
            value.function = method;
            push(value);
            break;
        }
        case LDVIRTFTN: {
            Method* const method = methodFor(own, u32(ins.number));
            if (!method) { missingHere(); return true; }
            Ins* const object = pop().ins;
            push(helper(help::virtualEntry, K_PTR, {object, symbol(SymKind::MethodPtr, method)}), &known.i->type);
            break;
        }
        case LOCALLOC: {
            if (own.outer) return unsupported("memory of its own on the stack");
            c.usesStack = true;
            Ins* const size = asKind(pop().ins, K_PTR, false);
            Ins* const at = place(c.make(Op::LocAlloc, K_PTR, size));
            at->flags |= NOT_NULL;
            push(at, &pointerTo(&known.u1->type)->type);
            break;
        }
        case CPBLK: {
            Ins *const size = asKind(pop().ins, K::I64, false), *const from = pop().ins, *const to = pop().ins;
            helper(help::copy, K::None, {to, from, size});
            break;
        }
        case INITBLK: {
            Ins *const size = asKind(pop().ins, K::I64, false), *const value = pop().ins, *const to = pop().ins;
            helper(help::fill, K::None, {to, value, size});
            break;
        }
        case UNALIGNED: break;
        case VOLATILE: ordered = ORDERED; break;
        case TAIL: tailed = true; break;
        case READONLY: readOnly = true; break;
        case 0x119: break;
        case CONSTRAINED: {
            constrained = classFor(own, u32(ins.number));
            if (!constrained || !needLayout(constrained)) { missingHere(); return true; }
            break;
        }
        case SIZEOF: if (Class* const cls = classAt(ins.number)) push(number(K::I32, sizeOf(&cls->type)), &known.i4->type); break;
        case MKREFANY: {
            Class* const cls = classAt(ins.number);
            if (!cls) return true;
            Slot* const slot = temporary(&known.typedRef->type);
            Ins* const at = slotAddress(slot);
            store(M_PTR, at, 0, symbol(SymKind::TypePtr, cls), nullptr, 0);
            store(M_PTR, at, sizeof(void*), pop().ins, nullptr, 0);
            store(M_PTR, at, 2 * sizeof(void*), symbol(SymKind::ClassPtr, cls), nullptr, 0);
            push({nullptr, &known.typedRef->type, slot});
            break;
        }
        case REFANYVAL: {
            Class* const cls = classAt(ins.number);
            if (!cls) return true;
            Ins* const from = addressOf(pop());
            Ins* const held = load(M_PTR, from, 2 * sizeof(void*), nullptr, 0);
            rarely(Cond::Ne, held, symbol(SymKind::ClassPtr, cls), [&] {
                helper(help::raiseMissing, K::None, {symbol(SymKind::Words, const_cast<char*>("System")), symbol(SymKind::Words, const_cast<char*>("InvalidCastException")), number(K_PTR, 0)}, false);
            });
            push(load(M_PTR, from, sizeof(void*), nullptr, 0), &cls->byref);
            break;
        }
        case REFANYTYPE: {
            Slot* const slot = temporary(&known.runtimeTypeHandle->type);
            store(M_PTR, slotAddress(slot), 0, load(M_PTR, addressOf(pop()), 0, nullptr, 0), nullptr, 0);
            push({nullptr, &known.runtimeTypeHandle->type, slot});
            break;
        }
        case ARGLIST: {
            if (!own.variable) return unsupported("arguments of any number where there are none");
            Class* const handle = KNOWN("System", "RuntimeArgumentHandle");
            if (!handle || !needLayout(handle)) { missingHere(); return true; }
            Slot* const slot = temporary(&handle->type);
            store(M_PTR, slotAddress(slot), 0, load(M_PTR, slotAddress(own.variable), 0, nullptr, 0), nullptr, 0);
            push({nullptr, &handle->type, slot});
            break;
        }
        // The other method takes over with the arguments of this one: a call, and its result is ours.
        case JMP: {
            if (own.outer) return unsupported("a jump into another method");
            for (size_t n = 0; n < own.arguments.size(); n++) argument(i64(n));
            importCall(u32(ins.number), CALL, nullptr, ins.at);
            if (!failed && now) importReturn(ins.at);
            break;
        }
        default: return unsupported("an instruction nobody knows");
    }
    return true;
}

void Importer::binary(u16 op) {
    const Value right = pop(), left = pop();
    if (!left.ins || !right.ins) { unsupported("arithmetic with structs"); return; }
    const K kind = std::max(left.ins->kind, right.ins->kind);
    Ins *a = asKind(left.ins, kind), *b = asKind(right.ins, kind);
    // Addresses stay addresses.
    Type* const whole = nativeInt(left.type) ? left.type : nativeInt(right.type) ? right.type : &known.i4->type;
    Type* type = left.type->byref || left.type->el == El::Ptr ? left.type : right.type->byref || right.type->el == El::Ptr ? right.type :
        kind == K::I32 ? whole : kind == K::I64 ? (left.ins->kind == K::I64 ? left.type : right.type) : kind == K::F32 ? &known.r4->type : &known.r8->type;
    if (left.type->byref && right.type->byref) type = &known.i->type;
    if (kind == K_PTR && isReference(type)) type = &known.i->type;
    if (isFloat(kind)) {
        switch (op) {
            case ADD: push(emit(Op::FAdd, kind, a, b), type); return;
            case SUB: push(emit(Op::FSub, kind, a, b), type); return;
            case MUL: push(emit(Op::FMul, kind, a, b), type); return;
            case DIV: push(emit(Op::FDiv, kind, a, b), type); return;
            case REM: push(kind == K::F32 ? helper(help::remainderF, kind, {a, b}) : helper(help::remainder, kind, {a, b}), type); return;
            default: unsupported("bits of real numbers"); return;
        }
    }
    Op to;
    switch (op) {
        case ADD: to = Op::Add; break;
        case SUB: to = Op::Sub; break;
        case MUL: to = Op::Mul; break;
        case AND: to = Op::And; break;
        case OR: to = Op::Or; break;
        case XOR: to = Op::Xor; break;
        case ADD_OVF: to = Op::AddOvf; break;
        case ADD_OVF_UN: to = Op::AddOvfU; break;
        case SUB_OVF: to = Op::SubOvf; break;
        case SUB_OVF_UN: to = Op::SubOvfU; break;
        case MUL_OVF: to = Op::MulOvf; break;
        case MUL_OVF_UN: to = Op::MulOvfU; break;
        default: {
            to = op == DIV ? Op::Div : op == DIV_UN ? Op::DivU : op == REM ? Op::Rem : Op::RemU;
            check(Exit::Divide, Cond::Eq, b, number(kind, 0));
            const i64 least = kind == K::I32 ? i64(INT32_MIN) : INT64_MIN;
            if ((op == DIV || op == REM) && b->op != Op::Const) {
                rarely(Cond::Eq, b, number(kind, -1), [&] { check(Exit::Overflow, Cond::Eq, a, number(kind, least)); });
            }
        }
    }
    if (to >= Op::AddOvf && to <= Op::MulOvfU && a->op == Op::Const && b->op == Op::Const) {
        i64 sum = 0;
        const bool wide = kind == K::I64;
        const bool over = to == Op::AddOvf ? (wide ? __builtin_add_overflow(a->imm, b->imm, &sum) : i64(i32(sum = a->imm + b->imm)) != a->imm + b->imm) :
            to == Op::MulOvf ? (wide ? __builtin_mul_overflow(a->imm, b->imm, &sum) : i64(i32(sum = a->imm * b->imm)) != a->imm * b->imm) : true;
        if (!over) return push(number(kind, sum), type);
    }
    push(emit(to, kind, a, b), type);
}

void Importer::shift(u16 op) {
    const Value by = pop(), value = pop();
    Ins* const amount = asKind(by.ins, value.ins->kind);
    push(emit(op == SHL ? Op::Shl : op == SHR ? Op::Shr : Op::ShrU, value.ins->kind, value.ins, amount), value.type);
}

void Importer::conversion(u16 op) {
    Value value = pop();
    if (value.isStruct()) value = {convert(value, &known.i->type), &known.i->type};
    Ins* a = value.ins;
    const bool real = isFloat(a->kind);
    const auto cut = [&](Op narrow, Type* type) {
        Ins* const whole = real ? emit(Op::FToInt, K::I32, a) : asKind(a, K::I32);
        push(emit(narrow, K::I32, whole), type);
    };
    switch (op) {
        case CONV_I1: return cut(Op::Sext8, &known.i1->type);
        case CONV_U1: return cut(Op::Zext8, &known.u1->type);
        case CONV_I2: return cut(Op::Sext16, &known.i2->type);
        case CONV_U2: return cut(Op::Zext16, &known.u2->type);
        case CONV_I4: return push(asKind(a, K::I32), &known.i4->type);
        case CONV_U4: return push(real ? emit(Op::Trunc, K::I32, emit(Op::FToInt, K::I64, a)) : asKind(a, K::I32), &known.u4->type);
        case CONV_I8: return push(asKind(a, K::I64), &known.i8->type);
        case CONV_I: return push(asKind(a, K_PTR), value.type->byref || value.type->el == El::Ptr ? value.type : &known.i->type);
        case CONV_U8: return push(real ? emit(Op::FToUInt, K::I64, a) : asKind(a, K::I64, false), &known.u8->type);
        case CONV_U: return push(real ? emit(Op::FToUInt, K_PTR, a) : asKind(a, K_PTR, false), value.type->byref || value.type->el == El::Ptr ? value.type : &known.u->type);
        case CONV_R4: return push(asKind(a, K::F32), &known.r4->type);
        case CONV_R8: return push(asKind(a, K::F64), &known.r8->type);
        case CONV_R_UN: return push(real ? asKind(a, K::F64) : emit(Op::UIntToF, K::F64, a), &known.r8->type);
        default: break;
    }
    // The checked ones.
    struct Goal { Type* type; i64 low; u64 high; };
    const auto goal = [&]() -> Goal {
        switch (op) {
            case CONV_OVF_I1: case CONV_OVF_I1_UN: return {&known.i1->type, INT8_MIN, INT8_MAX};
            case CONV_OVF_U1: case CONV_OVF_U1_UN: return {&known.u1->type, 0, UINT8_MAX};
            case CONV_OVF_I2: case CONV_OVF_I2_UN: return {&known.i2->type, INT16_MIN, INT16_MAX};
            case CONV_OVF_U2: case CONV_OVF_U2_UN: return {&known.u2->type, 0, UINT16_MAX};
            case CONV_OVF_I4: case CONV_OVF_I4_UN: return {&known.i4->type, INT32_MIN, INT32_MAX};
            case CONV_OVF_U4: case CONV_OVF_U4_UN: return {&known.u4->type, 0, UINT32_MAX};
            case CONV_OVF_I8: case CONV_OVF_I8_UN: return {&known.i8->type, INT64_MIN, INT64_MAX};
            case CONV_OVF_U8: case CONV_OVF_U8_UN: return {&known.u8->type, 0, UINT64_MAX};
            case CONV_OVF_I: case CONV_OVF_I_UN: return {&known.i->type, INTPTR_MIN, INTPTR_MAX};
            default: return {&known.u->type, 0, UINTPTR_MAX};
        }
    }();
    bool isUnsigned = op >= CONV_OVF_I1_UN && op <= CONV_OVF_U_UN;
    if (real) {
        if (goal.high == UINT64_MAX) return push(helper(help::toULong, K::I64, {asKind(a, K::F64)}), goal.type);
        a = helper(help::toLong, K::I64, {asKind(a, K::F64)});
        isUnsigned = false;
    }
    const bool wide = a->kind == K::I64;
    if (isUnsigned) {
        if (goal.high < (wide ? UINT64_MAX : u64(UINT32_MAX))) check(Exit::Overflow, Cond::GtU, a, number(a->kind, i64(goal.high)));
    } else {
        if (goal.low > (wide ? INT64_MIN : i64(INT32_MIN))) check(Exit::Overflow, Cond::Lt, a, number(a->kind, goal.low));
        if (goal.high < u64(wide ? INT64_MAX : i64(INT32_MAX))) check(Exit::Overflow, Cond::Gt, a, number(a->kind, i64(goal.high)));
    }
    push(asKind(a, stackKind(goal.type), !isUnsigned && goal.low < 0), goal.type);
}

void Importer::conditional(u16 op, u32 at, u32 target, u32 next) {
    if (op >= BR) op = u16(op - (BR - BR_S));
    if (op == BR_S) return enter(target, at);
    Ins *a, *b;
    Cond cond;
    if (op == BRTRUE_S || op == BRFALSE_S) {
        const Value value = pop();
        a = value.isStruct() ? convert(value, &known.i->type) : value.ins;
        b = number(a->kind, 0);
        cond = isFloat(a->kind) ? (op == BRTRUE_S ? Cond::FNe : Cond::FEq) : op == BRTRUE_S ? Cond::Ne : Cond::Eq;
    } else {
        b = pop().ins;
        a = pop().ins;
        if (!a || !b) { unsupported("structs are compared"); return; }
        const K kind = std::max(a->kind, b->kind);
        a = asKind(a, kind);
        b = asKind(b, kind);
        static constexpr Cond whole[] = {Cond::Eq, Cond::Ge, Cond::Gt, Cond::Le, Cond::Lt, Cond::Ne, Cond::GeU, Cond::GtU, Cond::LeU, Cond::LtU};
        static constexpr Cond real[] = {Cond::FEq, Cond::FGe, Cond::FGt, Cond::FLe, Cond::FLt, Cond::FNe, Cond::FGeU, Cond::FGtU, Cond::FLeU, Cond::FLtU};
        cond = isFloat(kind) ? real[op - BEQ_S] : whole[op - BEQ_S];
    }
    Ins* const test = compare(cond, a, b);
    if (test->op == Op::Const) return enter(test->imm ? target : next, at);
    if (target == next) return enter(next, at);
    Block* const from = now;
    Block *const yes = blockFor(target, at), *const no = blockFor(next, at);
    now = from;
    leaveStack(level->points[target]);
    leaveStack(level->points[next]);
    c.append(now, c.make(Op::Branch, K::None, test));
    c.link(now, yes);
    c.link(now, no);
    now = nullptr;
}

// ---- Fields

// Fields that may lie over others, or are reached through any address, are taken for everything.
static const void* aliasOf(const Field* field, const Type* through) {
    const bool loose = (field->parent->flags & flag::LAYOUT_MASK) == flag::EXPLICIT || (through && !through->byref && !isReference(through));
    return loose ? nullptr : field;
}

void Importer::loadField(u32 token, bool address) {
    Field* const field = fieldFor(*level, token);
    if (!field || !needLayout(field->parent)) { missingHere(); return; }
    const Value from = pop();
    if (field->isStatic()) return staticField(token, address ? LDSFLDA : LDSFLD);
    u32 at = field->offset;
    if (from.isStruct()) {
        if (address) { push(slotAddress(from.slot, at - HEADER), &field->type->cls->byref); return; }
        push(loadValue(field->type, slotAddress(from.slot), at - HEADER, nullptr, 0));
        return;
    }
    if (from.type->byref || from.type->el == El::Ptr || from.type->el == El::I || from.type->el == El::U || field->parent->valueType) at -= HEADER;
    Ins* const object = asKind(from.ins, K_PTR, false);
    if (address) {
        if (at >= HEADER || !from.type->byref) nullCheck(object);
        Ins* const place = offset(object, at);
        place->flags |= object->flags & (NOT_NULL | FRESH);
        push(place, &field->type->cls->byref);
        return;
    }
    if (at > 0x8000) nullCheck(object);
    push(loadValue(field->type, object, at, aliasOf(field, from.type), u8(MAY_BE_NULL | ordered)));
}

void Importer::storeField(u32 token) {
    Field* const field = fieldFor(*level, token);
    if (!field || !needLayout(field->parent)) { missingHere(); return; }
    if (field->isStatic()) {
        const Value value = pop();
        pop();
        push(value);
        return staticField(token, STSFLD);
    }
    const Value value = pop(), to = pop();
    u32 at = field->offset;
    if (to.isStruct()) return storeValue(field->type, slotAddress(to.slot), at - HEADER, value, nullptr, 0);
    if (to.type->byref || to.type->el == El::Ptr || to.type->el == El::I || to.type->el == El::U || field->parent->valueType) at -= HEADER;
    Ins* const object = asKind(to.ins, K_PTR, false);
    if (at > 0x8000) nullCheck(object);
    storeValue(field->type, object, at, value, aliasOf(field, to.type), u8(MAY_BE_NULL | ordered | (object->flags & FRESH)));
}

void Importer::staticField(u32 token, u16 op) {
    Field* const field = fieldFor(*level, token);
    if (!field || !needLayout(field->parent)) { missingHere(); return; }
    if (!field->isStatic() || field->isLiteral()) { unsupported("a field that is no static one"); return; }
    Class* const cls = field->parent;
    const Method* const method = level->method;
    // A static method or constructor of a class that asks for it has done this on its way in. An instance method
    // may be the first of all: an object can be made without a constructor, a struct needs none.
    if (cls != method->cls || (cls->flags & flag::BEFORE_FIELD_INIT) || !(method->isStatic() || method->isCtor() || cls->valueType)) initClass(cls);
    if (op == LDSFLD && !c.ahead && cls->init.load() == Init::Done && (field->flags & 0x20) && !field->perThread && isPlain(field->type) && !isReference(field->type)) {
        // Written once, and that has happened.
        const u8* const at = staticsOf(cls) + field->offset;
        const M mem = memoryOf(field->type);
        i64 value = 0;
        switch (mem) {
            case M::I8: value = *reinterpret_cast<const i8*>(at); break;
            case M::U8: value = *at; break;
            case M::I16: value = *reinterpret_cast<const i16*>(at); break;
            case M::U16: value = *reinterpret_cast<const u16*>(at); break;
            case M::I32: value = *reinterpret_cast<const i32*>(at); break;
            case M::F32: value = *reinterpret_cast<const u32*>(at); break;
            default: value = *reinterpret_cast<const i64*>(at);
        }
        return push(number(kindOf(mem), value), field->type);
    }
    Ins* place;
    if (field->perThread) {
        place = helper(help::perThread, K_PTR, {symbol(SymKind::FieldPtr, field)});
        place->flags |= NOT_NULL;
    } else {
        staticsOf(cls);
        place = symbol(SymKind::Statics, cls, field->offset);
    }
    if (op == LDSFLDA) return push(place, &field->type->cls->byref);
    if (op == LDSFLD) return push(loadValue(field->type, place, 0, field, ordered));
    storeValue(field->type, place, 0, pop(), field, ordered);
}

// ---- Arrays

// Gives the address the item is counted from; the scaled index goes with it when the size allows.
Ins* Importer::elementAddress(const Value& array, const Value& index, u32 size, bool plain, u8* shift, Ins** scaled) {
    Ins* const length = load(M::I32, array.ins, ARRAY_LENGTH, &aliasLength, MAY_BE_NULL);
    Ins* which = index.ins;
    if (which->kind == K::I64) {
        check(Exit::Index, Cond::GeU, which, emit(Op::Zext32, K::I64, length));
    } else {
        check(Exit::Index, Cond::GeU, which, length);
    }
    *scaled = nullptr;
    if (which->op == Op::Const && which->imm * i64(size) + ARRAY_DATA < 0x4000) return offset(array.ins, ARRAY_DATA + which->imm * i64(size));
    Ins* const items = offset(array.ins, ARRAY_DATA);
    items->flags |= NOT_NULL;
    if (plain) {
        *shift = u8(__builtin_ctz(size));
        *scaled = K_PTR == K::I32 ? asKind(which, K_PTR) : which;
        return items;
    }
    Ins* const wide = asKind(which, K_PTR, false);
    Ins* const at = emit(Op::Add, K_PTR, items, emit(Op::Mul, K_PTR, wide, number(K_PTR, size)));
    at->flags |= NOT_NULL;
    return at;
}

void Importer::loadElement(Type* type, M mem) {
    const Value index = pop(), array = pop();
    const bool plain = isPlain(type);
    u8 shift = 0;
    Ins* scaled;
    Ins* const at = elementAddress(array, index, plain ? memorySize(mem) : sizeOf(type), plain, &shift, &scaled);
    if (!now) return;
    if (!plain) return push(loadValue(type, at, 0, nullptr, 0));
    Ins* const item = load(mem, at, 0, isReference(type) ? &aliasReferences : aliasOf(mem), 0);
    if (scaled) {
        item->in[0] = at;
        item->imm = 0;
        item->in[1] = scaled;
        item->shift = shift;
    }
    push(item, type);
}

void Importer::storeElement(Type* type, M mem) {
    const Value value = pop(), index = pop(), array = pop();
    const bool plain = isPlain(type);
    if (isReference(type)) {
        Class* const held = array.type->el == El::SzArray ? array.type->cls->element : nullptr;
        const bool empty = value.ins->op == Op::Const && value.ins->imm == 0;
        const bool sure = held && ((held->flags & flag::SEALED_TYPE) || (array.ins->exact && assignable(value.type->cls, held)));
        if (!empty && !sure) helper(help::checkElement, K::None, {array.ins, value.ins});
    }
    u8 shift = 0;
    Ins* scaled;
    Ins* const at = elementAddress(array, index, plain ? memorySize(mem) : sizeOf(type), plain, &shift, &scaled);
    if (!now) return;
    if (!plain) return storeValue(type, at, 0, value, nullptr, 0);
    const bool reference = isReference(type);
    Ins* const store = c.make(reference ? Op::StoreRef : Op::Store, K::None, at, scaled, convert(value, type));
    store->mem = mem;
    store->shift = shift;
    store->alias = reference ? &aliasReferences : aliasOf(mem);
    if (!scaled) {
        i64 by = 0;
        fold(store->in[0], by);
        store->imm = by;
    }
    place(store);
}

void Importer::elementPointer(Class* cls) {
    const Value index = pop(), array = pop();
    u8 shift = 0;
    Ins* scaled;
    const u32 size = sizeOf(&cls->type);
    Ins* at = elementAddress(array, index, size, false, &shift, &scaled);
    at->flags |= NOT_NULL;
    push(at, &cls->byref);
}

// ---- Objects

Ins* Importer::newObject(Class* cls) {
    Ins* const object = c.make(Op::New, K_PTR);
    object->ref = cls;
    object->flags = NOT_NULL | FRESH;
    object->exact = cls;
    needTable(cls);
    return place(object);
}

void Importer::importBox(Class* cls) {
    if (isReference(&cls->type)) return;
    const Value value = pop();
    if (cls->nullable) {
        Ins* const object = helper(help::boxNullable, K_PTR, {symbol(SymKind::ClassPtr, cls), addressOf(value)});
        return push(object, &known.object->type);
    }
    Ins* const object = newObject(cls);
    storeValue(&cls->type, object, HEADER, value, nullptr, FRESH);
    push(object, &known.object->type);
}

Ins* Importer::unboxAddress(const Value& object, Class* cls) {
    Ins* const table = load(M_PTR, object.ins, 0, &aliasTable, MAY_BE_NULL);
    rarely(Cond::Ne, table, symbol(SymKind::Table, cls), [&] { helper(help::unbox, K_PTR, {object.ins, symbol(SymKind::ClassPtr, cls)}); });
    Ins* const at = offset(object.ins, HEADER);
    at->flags |= NOT_NULL;
    return at;
}

void Importer::unboxAny(Class* cls) {
    if (isReference(&cls->type)) return castTo(cls, false);
    const Value object = pop();
    if (cls->nullable) {
        Slot* const slot = temporary(&cls->type);
        helper(help::unboxNullable, K::None, {slotAddress(slot), object.ins, symbol(SymKind::ClassPtr, cls)});
        return push({nullptr, &cls->type, slot});
    }
    push(loadValue(&cls->type, unboxAddress(object, cls), 0, nullptr, 0));
}

void Importer::castTo(Class* cls, bool soft) {
    const Value from = pop();
    if (from.isStruct()) { unsupported("a struct is cast"); return; }
    Ins* const object = from.ins;
    // An object that is known to be one of them stays as it is.
    if (isReference(from.type) && isReference(&cls->type) && !cls->nullable && (object->exact ? assignable(object->exact, cls) : from.type->cls != known.object && assignable(from.type->cls, cls))) return push(object, from.type);
    if (object->op == Op::Const) return push(object, &cls->type);
    if (cls->nullable) cls = cls->arguments[0]->cls;
    Type* const type = isReference(&cls->type) ? &cls->type : &known.object->type;
    // A class that cannot be set up has no table to compare with, and no objects either.
    const bool usable = needTable(cls);
    const bool direct = !cls->isInterface() && !cls->isArray() && !cls->delegate;
    const bool exact = direct && ((cls->flags & flag::SEALED_TYPE) || cls->valueType);
    Block *const join = fresh(), *const look = fresh(), *const slow = fresh(!soft);
    Slot* const result = soft ? c.newSlot(8, 8, &known.object->type) : nullptr;
    if (soft) store(M_PTR, slotAddress(result), 0, object, nullptr, 0);
    branch(Cond::Eq, object, number(K_PTR, 0), join, look);
    now = look;
    if (!usable || cls->isInterface() || (cls->flags & flag::ABSTRACT_TYPE)) jump(slow);
    else branch(Cond::Eq, load(M_PTR, object, 0, &aliasTable, 0), symbol(SymKind::Table, cls), join, slow);
    now = slow;
    if (soft) {
        store(M_PTR, slotAddress(result), 0, exact ? number(K_PTR, 0) : helper(help::isInstance, K_PTR, {object, symbol(SymKind::ClassPtr, cls)}), nullptr, 0);
    } else {
        helper(help::cast, K_PTR, {object, symbol(SymKind::ClassPtr, cls)});
    }
    if (now) jump(join);
    now = join;
    push(soft ? load(M_PTR, slotAddress(result), 0, nullptr, 0) : object, type);
}

void Importer::token(u32 token) {
    void* handle = nullptr;
    Class* cls = known.runtimeTypeHandle;
    Value value;
    const u32 table = token >> 24;
    bool isField = table == FIELD;
    if (table == MEMBER_REF && !level->written) {
        const Blob blob = level->image->blob(MEMBER_REF, token & 0xFFFFFF, column::MEMBER_SIGNATURE);
        isField = blob.size && (*blob.data & 15) == 6;
    }
    if (level->written) {
        Object* const object = level->written->object(token);
        if (object && subclassOf(object->cls(), known.type)) {
            handle = value.token = typeFrom(object);
        } else if (object && subclassOf(object->cls(), KNOWN("System.Reflection", "FieldInfo"))) {
            isField = true;
            handle = fieldFrom(object);
            cls = known.runtimeFieldHandle;
        } else if (object) {
            handle = methodFrom(object);
            cls = known.runtimeMethodHandle;
        }
    } else if (isField) {
        handle = fieldFromToken(level->image, token, level->context);
        cls = known.runtimeFieldHandle;
    } else if (table == METHOD_DEF || table == MEMBER_REF || table == METHOD_SPEC) {
        handle = methodFromToken(level->image, token, level->context);
        cls = known.runtimeMethodHandle;
    } else if (table == TYPE_SPEC) {
        const Blob blob = level->image->blob(TYPE_SPEC, token & 0xFFFFFF, 0);
        Reader reader{blob.data, blob.data + blob.size};
        const Guard guard(typeLock);
        value.token = readType(level->image, reader, level->context);
        handle = value.token;
    } else if (Class* const type = classFromToken(level->image, token, level->context)) {
        handle = value.token = &type->type;
    }
    if (!handle) { missingHere(); return; }
    needLayout(cls);
    value.type = &cls->type;
    value.slot = temporary(value.type);
    // The handle of a type holds the object of it in the library of .NET.
    const SymKind kind = isField ? SymKind::FieldPtr : cls == known.runtimeMethodHandle ? SymKind::MethodPtr : known.core ? SymKind::TypeObject : SymKind::TypePtr;
    store(M_PTR, slotAddress(value.slot), 0, value.token ? symbol(kind, value.token->cls, value.token->byref) : symbol(kind, handle), nullptr, 0);
    push(value);
}

} // namespace clr
