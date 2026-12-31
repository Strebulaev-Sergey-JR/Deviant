// Exceptions. The way back is found by the chain of frames alone: a method with handlers keeps in
// memory whatever they need, so no registers have to be brought back.
#include <mutex>
#include <set>
#include "code.h"
#include "helpers.h"
#include "runtime.h"

namespace clr {

namespace {

struct Step {
    const uptr* record;                      // {the frame before, where it goes on}
    Frame frame;
    const Entering* boundary = nullptr;      // the way in this frame came through
    const Crossing* across = nullptr;        // the next one is told here and not by the chain
    const Thread* thread;

    // Whatever lies above the last call out of compiled code is passed over: there may be no chain.
    Step(const Thread* from, const void* start, const Crossing* out) : record(static_cast<const uptr*>(start)), across(out), thread(from) {}
    bool on(const uptr* at) const {
        const u8* const place = reinterpret_cast<const u8*>(at);
        return place >= thread->low && place + 2 * sizeof(uptr) <= thread->high && !(uintptr_t(at) & (sizeof(uptr) - 1));
    }
    // The next frame of compiled code, or a way in. False at the end.
    bool next() {
        boundary = nullptr;
        for (;;) {
            if (across) record = across->frame;
            across = nullptr;
            if (!on(record)) return false;
            frame = {record[1], record[0], nullptr, nullptr};
            const uptr* const before = reinterpret_cast<const uptr*>(record[0]);
            if (before <= record) return false;
            record = before;
            if (frame.pc == u64(uintptr_t(stubs.invokeReturn))) {
                boundary = *reinterpret_cast<Entering* const*>(frame.frame + ENTERING);
                across = boundary->out;
                return true;
            }
            frame.code = findCode(frame.pc - CALL_BACK);
            if (!frame.code) continue;
            frame.method = frame.code->method;
            return true;
        }
    }
};

const Guarded* handlerIn(const Frame& frame, Object* exception, const Thread* thread) {
    const u32 at = u32(frame.pc - CALL_BACK - u64(uintptr_t(frame.code->start)));
    for (const Guarded& guarded : frame.code->guarded) {
        if (at < guarded.start || at >= guarded.end || guarded.kind == CLAUSE_FINALLY || guarded.kind == CLAUSE_FAULT) continue;
        if (guarded.kind == CLAUSE_CATCH) {
            if (guarded.type && isInstance(exception, guarded.type)) return &guarded;
            continue;
        }
        Handling handling{};
        handling.outgoing = frame.code->outgoing;
        handling.frame = frame.frame;
        handling.isFilter = true;
        if (reinterpret_cast<CallHandler>(stubs.callHandler)(frame.code->start + guarded.filter, frame.frame, frame.code->outgoing, exception, &handling, const_cast<Thread*>(thread))) return &guarded;
    }
    return nullptr;
}

void runFinally(const Frame& frame, const Guarded* until, Object* exception, Thread* thread) {
    const u32 at = u32(frame.pc - CALL_BACK - u64(uintptr_t(frame.code->start)));
    for (const Guarded& guarded : frame.code->guarded) {
        if (&guarded == until) return;
        if (at < guarded.start || at >= guarded.end || (guarded.kind != CLAUSE_FINALLY && guarded.kind != CLAUSE_FAULT)) continue;
        Handling handling{};
        handling.outgoing = frame.code->outgoing;
        handling.frame = frame.frame;
        handling.ilStart = guarded.ilHandler;
        handling.ilEnd = guarded.ilHandlerEnd;
        reinterpret_cast<CallHandler>(stubs.callHandler)(frame.code->start + guarded.handler, frame.frame, frame.code->outgoing, exception, &handling, thread);
    }
}

// Forgets the blocks that ran deeper in the stack than a place.
void forget(Thread* thread, u64 place) { while (thread->handling && u64(uintptr_t(thread->handling)) < place) thread->handling = thread->handling->before; }

// Code outside on 32-bit Windows keeps a chain of its handlers on the stack, which begins at fs:[0].
// What lies below where the program goes on is gone, and is taken out of it.
void unlinkHandlers(u64 stack) {
#if CLR_X86 && defined(_WIN32)
    uptr record;
    __asm__ volatile("movl %%fs:0, %0" : "=r"(record));
    while (record != uptr(-1) && record < uptr(stack)) record = *reinterpret_cast<const uptr*>(record);
    __asm__ volatile("movl %0, %%fs:0" :: "r"(record) : "memory");
#endif
}

[[noreturn]] void resume(const void* at, u64 frame, u64 stack, Object* exception, Thread* thread) {
    unlinkHandlers(stack);
    reinterpret_cast<Resume>(stubs.resume)(at, frame, stack, exception, thread);
    __builtin_unreachable();
}

void keepTrace(Object* exception, const std::vector<u64>& trace, bool fresh) {
    if (!isInstance(exception, known.exception)) return;
    Field* const field = CLR_FIELD(known.exception, "_stackTrace");
    Array* const before = fresh ? nullptr : static_cast<Array*>(get<Object*>(exception, field));
    const u64 had = before ? before->length : 0;
    if (had > 4000) return;
    Array* const all = newArray(known.i8, had + trace.size());
    if (had) memcpy(all->data, before->data, had * 8);
    if (!trace.empty()) memcpy(all->data + had * 8, trace.data(), trace.size() * 8);
    store(&exception->at<Object*>(field->offset), static_cast<Object*>(all));
}

// What a game throws is often where it got stuck, also where it says nothing itself: the first of
// each kind from each place go into the report.
void tellThrown(Object* exception, const std::vector<u64>& trace, bool taken) {
    static constexpr size_t MOST = 24;
    static std::mutex lock;
    static std::set<std::pair<const Class*, u64>> told;
    static std::atomic<bool> enough{false};
    if (enough.load(std::memory_order_relaxed)) return;
    {
        const std::lock_guard guard(lock);
        if (told.size() >= MOST || !told.insert({exception->cls(), trace.empty() ? 0 : trace[0]}).second) return;
        enough = told.size() >= MOST;
    }
    std::string at;
    for (size_t n = 0; n < trace.size() && n < 8; n += 2) at += " < " + nameOf(reinterpret_cast<Method*>(uintptr_t(trace[n])));
    // Anything can be thrown, though C# only throws exceptions.
    String* const message = subclassOf(exception->cls(), known.exception) ? get<String*>(exception, CLR_FIELD(known.exception, "_message")) : nullptr;
    sys::report(format("thrown %s: %s%s%s", nameOf(exception->cls()).c_str(), message ? text(message).substr(0, 200).c_str() : "", at.c_str(), taken ? "" : ", left to the player").c_str());
}

[[noreturn]] __attribute__((noinline)) void throwIt(Object* exception, bool fresh) {
    Thread* const thread = self();
    thread->running = exception;
    const void* const start = __builtin_frame_address(0);
    // What runs from here on, runs as if the call out was over.
    const Crossing* const out = thread->out;
    thread->out = nullptr;
    const Guarded* found = nullptr;
    u64 goal = 0;
    bool filtered = false;
    {
        // First who takes it, while everything is still as it was.
        std::vector<u64>* trace = new std::vector<u64>();
        for (Step step(thread, start, out); step.next();) {
            if (step.boundary) { goal = step.frame.frame; break; }
            trace->push_back(u64(uintptr_t(step.frame.method)));
            trace->push_back(u64(i64(lineAt(step.frame.code, step.frame.pc - CALL_BACK))));
            found = handlerIn(step.frame, exception, thread);
            goal = step.frame.frame;
            if (found) break;
            if (thread->handling && thread->handling->isFilter && thread->handling->frame == step.frame.frame) { filtered = true; break; }
            goal = 0;
        }
        const std::vector<u64> kept = *trace;
        delete trace;
        if (fresh) tellThrown(exception, kept, found != nullptr);
        keepTrace(exception, kept, fresh);
    }
    if (!goal) {
        note("nobody takes an exception: %s: %s", nameOf(exception->cls()).c_str(), text(get<String*>(exception, CLR_FIELD(known.exception, "_message"))).c_str());
        eachFrame([](const Frame& frame) { note("    at %s", nameOf(frame.method, true).c_str()); return true; });
        fatal("the program cannot go on");
    }
    for (Step step(thread, start, out); step.next();) {
        const Frame& frame = step.frame;
        if (step.boundary) {
            forget(thread, frame.frame);
            thread->running = exception;
            resume(stubs.invokeThrown, frame.frame, frame.frame - (CLR_X86 ? 16 : 0), nullptr, thread);
        }
        const bool last = frame.frame == goal;
        if (last && filtered) resume(stubs.handlerThrown, frame.frame, thread->handling->stack, nullptr, thread);
        runFinally(frame, last ? found : nullptr, exception, thread);
        if (!last) continue;
        // A handler inside of a block that the engine runs goes on where that block is in the stack.
#if CLR_X86
        u64 stack = frame.code->stackSlot >= 0 ? *reinterpret_cast<const uptr*>(uptr(frame.frame) - uptr(frame.code->stackSlot)) : frame.frame - frame.code->frame;
#else
        u64 stack = frame.code->stackSlot >= 0 ? *reinterpret_cast<const u64*>(frame.frame + u64(frame.code->stackSlot)) : frame.frame - frame.code->outgoing;
#endif
        for (; thread->handling; thread->handling = thread->handling->before) {
            const Handling& handling = *thread->handling;
            if (handling.frame == frame.frame && !handling.isFilter && handling.ilStart <= found->ilTry && found->ilTry < handling.ilEnd) { stack = handling.stack - handling.outgoing; break; }
            if (u64(uintptr_t(&handling)) >= frame.frame) break;
        }
        thread->running = nullptr;
        resume(frame.code->start + found->handler, frame.frame, stack, exception, thread);
    }
    fatal("the way back is gone");
}

// Which methods were running, for whoever reads the log after a failure of the engine itself.
void tellFrames(const uptr* frame) {
    const Thread* const thread = self();
    if (!thread) return;
    for (int most = 60; most && reinterpret_cast<const u8*>(frame) >= thread->low && reinterpret_cast<const u8*>(frame) < thread->high && !(uintptr_t(frame) & (sizeof(uptr) - 1)); most--) {
        if (const Code* const code = findCode(frame[1] - CALL_BACK)) note("    in %s at %x, IL %x", nameOf(code->method, true).c_str(), u32(frame[1] - u64(uintptr_t(code->start))), u32(lineAt(code, frame[1] - CALL_BACK)));
        const uptr* const above = reinterpret_cast<const uptr*>(frame[0]);
        if (above <= frame) break;
        frame = above;
    }
}

#if CLR_X86
bool onFault(sys::Registers& registers, sys::Fault, u64 address) {
    const Code* const code = findCode(registers.pc);
    if (!code) {
        const auto wide = [](u64 value) { return static_cast<unsigned long long>(value); };
        note("a failure at %llx %s reaching for %llx, frame %llx, stack %llx", wide(registers.pc), sys::moduleAt(registers.pc).c_str(), wide(address), wide(registers.x[5]), wide(registers.sp));
        if (compiling) note("    while compiling %s", nameOf(compiling, true).c_str());
        tellFrames(reinterpret_cast<const uptr*>(uptr(registers.x[5])));
        return false;
    }
    // It looks as if the failing instruction had called what raises the exception.
    registers.sp -= 4;
    *reinterpret_cast<uptr*>(uptr(registers.sp)) = uptr(registers.pc) + CALL_BACK;
    registers.pc = u64(uintptr_t(&help::raiseNull));
    return true;
}

#else
bool onFault(sys::Registers& registers, sys::Fault, u64 address) {
    const Code* const code = findCode(registers.pc);
    if (!code) {
        const auto wide = [](u64 value) { return static_cast<unsigned long long>(value); };
        note("a failure at %llx %s reaching for %llx, called from %llx %s, frame %llx, stack %llx", wide(registers.pc), sys::moduleAt(registers.pc).c_str(), wide(address), wide(registers.x[30]), sys::moduleAt(registers.x[30]).c_str(), wide(registers.x[29]), wide(registers.sp));
        if (compiling) note("    while compiling %s", nameOf(compiling, true).c_str());
        if (const Code* const by = findCode(registers.x[30] - CALL_BACK)) note("    called by %s at %x", nameOf(by->method, true).c_str(), u32(registers.x[30] - u64(uintptr_t(by->start))));
        tellFrames(reinterpret_cast<const uptr*>(registers.x[29]));
        return false;
    }
    // It looks as if the failing instruction had called what raises the exception. A method that
    // keeps no frame gets one, or its caller could not be found.
    if (!code->frame) {
        registers.sp -= 16;
        reinterpret_cast<u64*>(registers.sp)[0] = registers.x[29];
        reinterpret_cast<u64*>(registers.sp)[1] = registers.x[30];
        registers.x[29] = registers.sp;
    }
    registers.x[30] = registers.pc + 4;
    registers.pc = u64(uintptr_t(&help::raiseNull));
    return true;
}
#endif

} // namespace

void watchFaults() {
    sys::onFault(onFault);
    beforeEnd = [] { tellFrames(static_cast<const uptr*>(__builtin_frame_address(0))); };
}

void walk(bool (*each)(const Frame& frame, void* data), void* data) {
    for (Step step(self(), __builtin_frame_address(0), self()->out); step.next();) if (!step.boundary && !each(step.frame, data)) return;
}

Method* callerOf(int skip) {
    Method* found = nullptr;
    eachFrame([&](const Frame& frame) {
        if (frame.code->wrapper) return true;
        if (skip--) return true;
        found = frame.method;
        return false;
    });
    return found;
}

void raise(Object* exception) {
    if (!exception) exception = makeException("System", "NullReferenceException");
    throwIt(exception, true);
}
void raiseOn(Object* exception) { throwIt(exception, false); }
void raise(Class* cls, const char* message) { raise(makeException(cls, message)); }
void raise(const char* name, const char* message) { raise(makeException("System", name, message)); }
void raiseNull(const char* argument) {
    if (!argument) raise("NullReferenceException");
    Object* const exception = makeException("System", "ArgumentNullException");
    store(&exception->at<Object*>(CLR_FIELD(exception->cls(), "m_paramName")->offset), static_cast<Object*>(newString(argument)));
    raise(exception);
}
void raiseMissing() {
    const char* const text = kept(missing());
    raise(strstr(text, "the field") ? "MissingFieldException" : strstr(text, "the method") ? "MissingMethodException" : "TypeLoadException", text);
}

Object* makeException(Class* cls, const char* message) {
    Object* const exception = newObject(cls);
    needMethods(cls);
    if (Method* const make = constructorOf(cls, {})) {
        Object* thrown = nullptr;
        invoke(make, exception, nullptr, &thrown);
    }
    if (message) store(&exception->at<Object*>(CLR_FIELD(known.exception, "_message")->offset), static_cast<Object*>(newString(message)));
    return exception;
}
Object* makeException(const char* space, const char* name, const char* message) {
    Class* const cls = findKnown(space, name);
    return makeException(cls ? cls : known.exception, message);
}

} // namespace clr
