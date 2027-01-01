// A lock nobody else wants is a number in the object: who holds it and how often. Only when a
// second thread comes by does it get a monitor of its own, with a list of who waits.
#include "locks.h"

#include "threads.h"

#include <chrono>
#include <condition_variable>

namespace clr {

namespace {

// The lowest two bits tell: 0 nobody holds it, 1 the number of times and the thread, 2 a monitor.
// The word is as wide as an address: the thread is in its upper half, the number of times in the lower.
constexpr uptr THIN = 1, FAT = 2, KIND = 3, ONE = 4;
constexpr u32 HALF = sizeof(uptr) * 4;
constexpr uptr LOW = (uptr(1) << HALF) - 1;
constexpr u32 MOST_MONITORS = CLR_X86 ? 1 << 18 : 1 << 20;
bool fits(u32 owner) { return owner <= LOW; }      // in 32 bits a later thread always takes a monitor
uptr thin(u32 owner, u32 times) { return uptr(owner) << HALF | uptr(times) << 2 | THIN; }
u32 ownerIn(uptr word) { return u32(word >> HALF); }
u32 timesIn(uptr word) { return u32((word & LOW) >> 2); }

struct Waiter {
    Waiter* next = nullptr;
    std::condition_variable woken;
    bool called = false;
};

struct Monitor {
    std::mutex mutex;
    std::condition_variable free;
    u32 owner = 0, times = 0;
    int wanted = 0;                          // threads on their way in
    Waiter *first = nullptr, *last = nullptr;
    Object* object = nullptr;
    Monitor* next = nullptr;                 // of the unused ones
};

std::mutex tableLock;
std::vector<Monitor*> monitors;
Monitor* unused;

Monitor* monitorOf(Object* object) {
    uptr word = object->lock.load(std::memory_order_acquire);
    if ((word & KIND) == FAT) return monitors[word >> 2];
    const std::lock_guard guard(tableLock);
    // The table may move while others read it, so it has room for all there can be.
    if (monitors.capacity() < MOST_MONITORS) monitors.reserve(MOST_MONITORS);
    word = object->lock.load(std::memory_order_acquire);
    if ((word & KIND) == FAT) return monitors[word >> 2];
    Monitor* monitor = unused;
    u32 number;
    if (monitor) {
        number = monitor->owner;                    // where it lies is kept there while nobody uses it
        unused = monitor->next;
    } else {
        if (monitors.size() == MOST_MONITORS) fatal("there are too many locks");
        monitor = new Monitor();
        number = u32(monitors.size());
        monitors.push_back(monitor);
    }
    monitor->next = nullptr;
    monitor->object = object;
    do {
        monitor->owner = (word & KIND) == THIN ? ownerIn(word) : 0;
        monitor->times = (word & KIND) == THIN ? timesIn(word) : 0;
    } while (!object->lock.compare_exchange_weak(word, uptr(number) << 2 | FAT, std::memory_order_acq_rel));
    return monitor;
}

struct Until {
    bool forever;
    std::chrono::steady_clock::time_point end;
    explicit Until(i32 milliseconds) : forever(milliseconds < 0), end(std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds < 0 ? 0 : milliseconds)) {}
    bool wait(std::condition_variable& on, std::unique_lock<std::mutex>& guard) const {
        if (forever) { on.wait(guard); return true; }
        return on.wait_until(guard, end) == std::cv_status::no_timeout;
    }
};

} // namespace

void checkInterrupted(Thread* thread) {
    // One that is to end is woken in the same way.
    checkEnding();
    if (thread->interrupted.exchange(false) && !thread->ending) raise(makeException("System.Threading", "ThreadInterruptedException", "Thread was interrupted from a waiting state."));
}

bool enter(Object* object, i32 milliseconds) {
    Thread* const thread = self();
    const u32 own = thread->id;
    uptr word = object->lock.load(std::memory_order_relaxed);
    for (int turn = 0; turn < 64; turn++) {
        if (!word && fits(own)) {
            if (object->lock.compare_exchange_weak(word, thin(own, 1), std::memory_order_acquire)) return true;
        } else if ((word & KIND) == THIN && ownerIn(word) == own && (word & LOW) < LOW - 0xF) {
            if (object->lock.compare_exchange_weak(word, word + ONE, std::memory_order_acquire)) return true;
        } else if ((word & KIND) == FAT || !word) {
            break;
        } else {
            // Most are held for a moment only.
            if (!milliseconds) return false;
            sys::yield();
            word = object->lock.load(std::memory_order_relaxed);
        }
    }
    Monitor* const monitor = monitorOf(object);
    std::unique_lock guard(monitor->mutex);
    const Until until(milliseconds);
    while (monitor->owner && monitor->owner != own) {
        if (!milliseconds) return false;
        monitor->wanted++;
        thread->entering = monitor;
        const bool more = thread->interrupted || until.wait(monitor->free, guard);
        thread->entering = nullptr;
        monitor->wanted--;
        if (thread->interrupted) {
            // An exception does not give back what C++ holds.
            guard.unlock();
            checkInterrupted(thread);
            guard.lock();
            continue;
        }
        if (!more && monitor->owner && monitor->owner != own) return false;
    }
    monitor->owner = own;
    monitor->times++;
    return true;
}

bool leave(Object* object) {
    const u32 own = self()->id;
    uptr word = object->lock.load(std::memory_order_relaxed);
    while ((word & KIND) == THIN) {
        if (ownerIn(word) != own) return false;
        const uptr next = timesIn(word) > 1 ? word - ONE : 0;
        if (object->lock.compare_exchange_weak(word, next, std::memory_order_release)) return true;
    }
    if (!word) return false;
    Monitor* const monitor = monitorOf(object);
    const std::lock_guard guard(monitor->mutex);
    if (monitor->owner != own) return false;
    if (--monitor->times) return true;
    monitor->owner = 0;
    if (monitor->wanted) monitor->free.notify_one();
    return true;
}

bool holds(Object* object) {
    const u32 own = self()->id;
    const uptr word = object->lock.load();
    if ((word & KIND) != FAT) return (word & KIND) == THIN && ownerIn(word) == own;
    Monitor* const monitor = monitorOf(object);
    const std::lock_guard guard(monitor->mutex);
    return monitor->owner == own;
}
bool isLocked(Object* object) {
    const uptr word = object->lock.load();
    if ((word & KIND) != FAT) return word != 0;
    Monitor* const monitor = monitorOf(object);
    const std::lock_guard guard(monitor->mutex);
    return monitor->owner != 0;
}

bool waitOn(Object* object, i32 milliseconds) {
    Thread* const thread = self();
    checkInterrupted(thread);
    Monitor* const monitor = monitorOf(object);
    auto* const waiter = new Waiter();
    bool called;
    {
        std::unique_lock guard(monitor->mutex);
        const u32 times = monitor->times;
        (monitor->last ? monitor->last->next : monitor->first) = waiter;
        monitor->last = waiter;
        monitor->owner = 0;
        monitor->times = 0;
        if (monitor->wanted) monitor->free.notify_one();
        thread->waiting = waiter;
        const Until until(milliseconds);
        while (!waiter->called && !thread->interrupted.load()) if (!until.wait(waiter->woken, guard)) break;
        thread->waiting = nullptr;
        called = waiter->called;
        if (!called) {
            Waiter** at = &monitor->first;
            Waiter* before = nullptr;
            while (*at != waiter) { before = *at; at = &before->next; }
            *at = waiter->next;
            if (monitor->last == waiter) monitor->last = before;
        }
        while (monitor->owner) {
            monitor->wanted++;
            monitor->free.wait(guard);
            monitor->wanted--;
        }
        monitor->owner = thread->id;
        monitor->times = times;
    }
    delete waiter;
    if (!called) checkInterrupted(thread);
    return called;
}

bool pulse(Object* object, bool all) {
    if (!holds(object)) return false;
    if ((object->lock.load() & KIND) != FAT) return true;  // nobody can be waiting
    Monitor* const monitor = monitorOf(object);
    const std::lock_guard guard(monitor->mutex);
    while (Waiter* const waiter = monitor->first) {
        monitor->first = waiter->next;
        if (!monitor->first) monitor->last = nullptr;
        waiter->called = true;
        waiter->woken.notify_one();
        if (!all) break;
    }
    return true;
}

void interrupt(Thread* thread) {
    thread->interrupted = true;
    if (auto* const waiter = static_cast<Waiter*>(thread->waiting)) waiter->woken.notify_all();
    if (auto* const monitor = static_cast<Monitor*>(thread->entering)) {
        const std::lock_guard guard(monitor->mutex);
        monitor->free.notify_all();
    }
    sys::wake(thread->native);
}

void forgetMonitors() {
    // A thread that stands still may be busy with the table; then there is a next time.
    const std::unique_lock guard(tableLock, std::try_to_lock);
    if (!guard) return;
    for (size_t n = 0; n < monitors.size(); n++) {
        Monitor* const monitor = monitors[n];
        if (!monitor->object || isMarked(monitor->object)) continue;
        monitor->object = nullptr;
        monitor->owner = u32(n);
        monitor->times = 0;
        monitor->next = unused;
        unused = monitor;
    }
}

} // namespace clr
