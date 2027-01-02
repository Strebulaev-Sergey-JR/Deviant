#include "reflection.h"
#include "threads.h"

#include <chrono>
#include <condition_variable>

#include "code.h"
#include "core.h"
#include "locks.h"
#include "pool.h"
#include "program.h"

namespace clr {

std::recursive_mutex threadLock;
Thread* threads;
Object* domain;

namespace {

// What stays of a thread for those who still ask for it.
struct Life {
    sys::Handle done;
    std::atomic<Thread*> thread;
};

std::atomic<u32> nextId{1};
std::atomic<int> foreground;
std::atomic_ref<u32> stateField(Object* internal) { return std::atomic_ref<u32>(internal->at<u32>(CLR_FIELD(known.internalThread, "state")->offset)); }
Thread* finalizer;
std::mutex endLock;
std::condition_variable ended;
bool finalizerBusy;

Life* lifeOf(Object* internal) { return get<Life*>(internal, CLR_EITHER(known.internalThread, "longlived", "synch_cs")); }

Object* setUp(Object* internal) {
    internal->at<Life*>(CLR_EITHER(known.internalThread, "longlived", "synch_cs")->offset) = new Life{sys::newEvent(true, false, nullptr, 0, nullptr), {nullptr}};
    internal->at<i32>(CLR_FIELD(known.internalThread, "managed_id")->offset) = i32(nextId++);
    internal->at<i32>(CLR_FIELD(known.internalThread, "priority")->offset) = 2;
    internal->at<u8>(CLR_FIELD(known.internalThread, "apartment_state")->offset) = 2;
    internal->at<u32>(CLR_FIELD(known.internalThread, "state")->offset) = UNSTARTED;
    if (known.core) {
        // The library of .NET asks about a thread by this, and hands it to QCalls.
        const u32 weak = newHandle(internal, Hold::Weak);
        internal->at<void*>(CLR_FIELD(known.thread, "_DONT_USE_InternalThread")->offset) = handleAddress(weak);
        internal->at<i32>(CLR_FIELD(known.thread, "_managedThreadId")->offset) = internal->at<i32>(CLR_FIELD(known.thread, "managed_id")->offset);
    }
    return internal;
}
Object* newInternal() { return setUp(newObject(known.internalThread)); }

void belongTo(Thread* thread, Object* internal) {
    store(&thread->object, internal);
    lifeOf(internal)->thread = thread;
    internal->at<i64>(CLR_FIELD(known.internalThread, "thread_id")->offset) = i64(sys::threadId());
    internal->at<Thread*>(CLR_FIELD(known.internalThread, "runtime_thread_info")->offset) = thread;
    // The program waits at its end for all that are not in the background.
    if (!(stateField(internal).load() & BACKGROUND)) foreground++;
}

} // namespace

// Calls those who listen to an event of the domain.
void tellDomain(const char* event, Object* about) {
    if (!domain) return;                 // the library of .NET has none
    Object* const listener = get<Object*>(domain, fieldOf(domain->cls(), event));
    if (!listener) return;
    Object* thrown = nullptr;
    void* arguments[] = {domain, about};
    invoke(findMethod(listener->cls(), "Invoke", 2), listener, arguments, &thrown);
}

namespace {

// What the program's own code loads or looks for, those who listen to the domain are told: a mod
// loader finds the libraries of its mods this way.
void loaded(Assembly* assembly) {
    if (!self() || !domain || !get<Object*>(domain, fieldOf(domain->cls(), "AssemblyLoad"))) return;
    // A method of the library's own wraps the assembly in what the listeners take.
    Method* const tell = findMethod(domain->cls(), "DoAssemblyLoad", 1);
    if (!tell) return;
    void* arguments[] = {assemblyObject(assembly)};
    Object* thrown = nullptr;
    invoke(tell, domain, arguments, &thrown);
}

Assembly* asked(const AssemblyName& name, Assembly* asking) {
    static thread_local bool within = false;
    if (within || !self() || !domain) return nullptr;
    Object* const listener = get<Object*>(domain, fieldOf(domain->cls(), "AssemblyResolve"));
    if (!listener) return nullptr;
    // A method of the library's own asks them one after the other.
    Method* const ask = findMethod(domain->cls(), "DoAssemblyResolve", 3);
    if (!ask) return nullptr;
    u8 reflectionOnly = 0;
    void* arguments[] = {newString(name.full()), asking ? assemblyObject(asking) : nullptr, &reflectionOnly};
    Object* thrown = nullptr;
    within = true;
    Object* const found = invoke(ask, domain, arguments, &thrown);
    within = false;
    return found && !thrown ? assemblyFrom(found) : nullptr;
}

} // namespace

void hearOfAssemblies() {
    askForAssembly = asked;
    tellOfAssembly = loaded;
}

void unhandled(Object* exception) {
    if (known.core) return core::unhandled(exception);
    Object* again = nullptr;
    Class* const cls = findKnown("System", "UnhandledExceptionEventArgs");
    if (Method* const make = constructorOf(cls, {known.object, known.boolean})) {
        Object* const about = newObject(cls);
        u8 ends = 1;
        void* arguments[] = {exception, &ends};
        invoke(make, about, arguments, &again);
        if (!again) tellDomain("UnhandledException", about);
    }
    std::string text = "an exception that cannot tell its own name";
    if (Method* const say = findMethod(known.object, "ToString", 0)) {
        if (Object* const said = invoke(virtualTarget(exception->cls(), say), exception, nullptr, &again); said && !again) text = clr::text(static_cast<String*>(said));
    }
    note("\nUnhandled Exception:\n%s", text.c_str());
}

namespace {

struct Starting { Object* internal; Object* managed; Object* start; Object* argument; std::atomic<int> ready; };

void runThread(void* argument) {
    auto* const starting = static_cast<Starting*>(argument);
    Object* volatile managed = starting->managed;
    Thread* const thread = attach();
    thread->ownStart = true;
    belongTo(thread, starting->internal);
    store(&thread->managed, starting->managed);
    Object* volatile start = starting->start;
    Object* volatile given = starting->argument;
    changeState(thread->object, RUNNING, UNSTARTED);
    starting->ready = 1;  // from here on it belongs to nobody but the one who made it
    Object* thrown = nullptr;
    if (known.core) {
        // The library has kept what is to run, and runs it with the culture and context it took along.
        invoke(findMethod(known.thread, "StartCallback", 0, false), managed, nullptr, &thrown);
    } else {
        Method* const run = findMethod(start->cls(), "Invoke", -1, false);
        void* arguments[] = {given};
        invoke(run, start, arguments, &thrown);
    }
    if (thrown && !isInstance(thrown, known.threadAbort)) {
        unhandled(thrown);
        if (!threadsMayFail()) endAtOnce(1);
    }
    detach(thread);
}

void finalize(void*) {
    Thread* const thread = finalizer = attach();
    sys::nameThread("clr finalizer");
    changeState(internalOf(thread), BACKGROUND, 0);
    Method* const last = findMethod(known.object, "Finalize", 0);
    for (;;) {
        waitForFinalizable();
        while (Object* const object = nextFinalizable()) {
            Object* thrown = nullptr;
            if (Method* const method = virtualTarget(object->cls(), last)) invoke(method, object, nullptr, &thrown);
            if (thrown) note("a finalizer of %s failed: %s", nameOf(object->cls()).c_str(), nameOf(thrown->cls()).c_str());
        }
        const std::lock_guard guard(endLock);
        finalizerBusy = false;
        ended.notify_all();
    }
}

} // namespace

Thread* attach() {
    if (Thread* const already = self()) return already;
    auto* const thread = new Thread();
    thread->id = nextId++;
    thread->native = sys::attachNative();
    sys::stackBounds(&thread->low, &thread->high);
    thread->statics = sys::pages(THREAD_STATICS);
    {
        const Guard guard(threadLock);
        thread->marking = isMarking();
        thread->next = threads;
        threads = thread;
        sys::setCurrent(thread);
    }
    return thread;
}

void detach(Thread* thread) {
    if (thread->leaving) return;
    thread->leaving = true;
    if (thread->object) {
        Life* const life = lifeOf(thread->object);
        changeState(thread->object, STOPPED, 0);
        const bool counted = !(stateOf(thread->object) & BACKGROUND);
        life->thread = nullptr;
        sys::setEvent(life->done);
        if (counted) {
            const std::lock_guard guard(endLock);
            foreground--;
            ended.notify_all();
        }
    }
    leaveHeap(thread);
    {
        const Guard guard(threadLock);
        // While it is still among the threads: what it found is marked already, and what that holds is
        // only looked at once the collector has it.
        if (thread->shaded) giveShaded(thread);
        for (Thread** at = &threads; *at; at = &(*at)->next) if (*at == thread) { *at = thread->next; break; }
        sys::setCurrent(nullptr);
    }
    delete thread->shaded;
    sys::detachNative(thread->native);
    sys::freePages(thread->statics, THREAD_STATICS);
    delete thread;
    leavePool();
}

Object* internalOf(Thread* thread) {
    if (!thread->object) {
        belongTo(thread, newInternal());
        changeState(thread->object, RUNNING, UNSTARTED);
    }
    return thread->object;
}

Object* currentThread() {
    Thread* const thread = self();
    if (!thread->managed) {
        Object* const internal = internalOf(thread);
        Object* const managed = known.mono2 || known.core ? internal : newObject(known.thread);
        if (!known.mono2 && !known.core) store(&managed->at<Object*>(CLR_FIELD(known.thread, "internal_thread")->offset), internal);
        store(&thread->managed, managed);
    }
    if (!known.mono2 && !known.core) {
        Field* const current = CLR_FIELD(known.thread, "current_thread");
        store(reinterpret_cast<Object**>(thread->statics + current->offset), thread->managed);
    }
    return thread->managed;
}

Thread* threadOf(Object* internal) { return internal ? lifeOf(internal)->thread.load() : nullptr; }

void constructInternal(Object* managed) {
    if (known.mono2 || known.core) setUp(managed);
    else store(&managed->at<Object*>(CLR_FIELD(known.thread, "internal_thread")->offset), newInternal());
}
i32 nextManagedId() { return i32(nextId++); }
Object* innerOf(Object* managed) { return known.mono2 || known.core ? managed : get<Object*>(managed, CLR_FIELD(known.thread, "internal_thread")); }

void forgetThread(Object* internal) {
    Life* const life = lifeOf(internal);
    if (!life || life->thread.load()) return;
    internal->at<Life*>(CLR_EITHER(known.internalThread, "longlived", "synch_cs")->offset) = nullptr;
    sys::close(life->done);
    sys::freeNative(get<void*>(internal, CLR_EITHER(known.internalThread, "name_chars", "name")));
    delete life;
}

bool startThread(Object* managed, Object* start) {
    Object* const internal = innerOf(managed);
    if (!(stateOf(internal) & UNSTARTED)) raise(makeException("System.Threading", "ThreadStateException", "Thread has already been started."));
    // Kept alive by this stack until the thread has taken it over.
    Starting starting{internal, managed, start, known.core ? nullptr : get<Object*>(managed, CLR_FIELD(known.thread, "m_ThreadStartArg")), {0}};
    const i32 stack = get<i32>(internal, CLR_FIELD(known.internalThread, "stack_size"));
    if (!sys::start(runThread, &starting, stack > 0 ? size_t(stack) : 1 << 20)) return false;
    while (!starting.ready) sys::yield();
    return true;
}

[[noreturn]] static void endNow(Thread* thread) {
    thread->ending = Thread::ON_ITS_WAY;
    thread->interrupted = false;
    raise(makeException("System.Threading", "ThreadAbortException", "Thread was being aborted."));
}

void askToEnd(Object* internal, Object* reason) {
    changeState(internal, ABORT_REQUESTED, 0);
    if (stateOf(internal) & UNSTARTED) { changeState(internal, STOPPED, UNSTARTED); sys::setEvent(lifeOf(internal)->done); return; }
    {
        const Guard guard(threadLock);
        Thread* const thread = threadOf(internal);
        if (!thread || thread->ending) return;
        store(&thread->endReason, reason);
        thread->ending = Thread::ASKED;
        if (thread != self()) return interrupt(thread);
    }
    endNow(self());
}

static bool isCleaningUp() {
    bool found = false;
    eachFrame([&](const Frame& frame) {
        const u32 il = u32(lineAt(frame.code, frame.pc - 4));
        for (const Guarded& one : frame.code->guarded) found |= (one.kind == CLAUSE_FINALLY || one.kind == CLAUSE_FAULT) && one.ilHandler <= il && il < one.ilHandlerEnd;
        return !found;
    });
    return found;
}
void checkEnding() {
    Thread* const thread = self();
    // What cleans up, and what sets up a class for everyone, is left to finish.
    if (thread->ending == Thread::ASKED && !thread->handling && !thread->initializing && !isCleaningUp()) [[unlikely]] endNow(thread);
}
void checkEndingAgain() {
    if (self()->ending == Thread::ON_ITS_WAY && !self()->handling) endNow(self());
}
void forgiveEnding() {
    Thread* const thread = self();
    thread->ending = 0;
    thread->endReason = nullptr;
    changeState(internalOf(thread), 0, ABORT_REQUESTED);
}

bool join(Object* internal, i32 milliseconds) {
    if (stateOf(internal) & UNSTARTED) raise(makeException("System.Threading", "ThreadStateException", "Thread has not been started."));
    const sys::Handle done = lifeOf(internal)->done;
    changeState(internalOf(self()), WAITING, 0);
    const u32 result = sys::wait(&done, 1, false, milliseconds);
    changeState(internalOf(self()), 0, WAITING);
    if (result == sys::WAIT_ALERTED) checkInterrupted(self());
    return result == 0;
}

void changeState(Object* internal, u32 set, u32 clear) {
    std::atomic_ref<u32> state = stateField(internal);
    u32 before = state.load();
    while (!state.compare_exchange_weak(before, (before & ~clear) | set)) {}
    Life* const life = lifeOf(internal);
    // Whether the program waits for it at its end may change while it runs.
    if ((set | clear) & BACKGROUND && life->thread.load() && ((before & BACKGROUND) != 0) != ((((before & ~clear) | set) & BACKGROUND) != 0)) {
        const std::lock_guard guard(endLock);
        foreground += set & BACKGROUND ? -1 : 1;
        ended.notify_all();
    }
}
u32 stateOf(Object* internal) { return stateField(internal).load(); }

void waitForFinalizers() {
    if (self() == finalizer) return;
    std::unique_lock guard(endLock);
    finalizerBusy = true;
    wakeFinalizer();
    ended.wait_for(guard, std::chrono::seconds(30), [] { return !finalizerBusy; });
}
void waitForForeground() {
    std::unique_lock guard(endLock);
    // The one that waits is one of them.
    ended.wait(guard, [] { return foreground.load() <= 1; });
}

void startThreads() {
    internalOf(self());
    currentThread();
    if (!known.core) {
        Class* const cls = findKnown("System", "AppDomain");
        domain = permanent(newObject(cls));
        static int anything;
        domain->at<void*>(CLR_FIELD(cls, "_mono_app_domain")->offset) = &anything;
    }
    sys::start(finalize, nullptr, 1 << 20);
}

} // namespace clr
