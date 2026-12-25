// What the translator asks of the system it runs on. Inside Windows there is no library to rely on:
// the translator is there before all of them.
#pragma once
#include <cstddef>
#include <cstdint>

namespace cpu::system {

uint32_t* takeCodeRoom(size_t size);
void giveCodeRoom(uint32_t* room, size_t size);
// New code was written there: the processor may still know what it was before.
void clean(uint32_t* from, uint32_t* to);
// Counts up all the time.
uint64_t ticks();
// Sleeps for as long as the value is the one given, or shorter.
void waitWhile(const uint32_t* value, uint32_t is);
void wake(const uint32_t* value);

// Whether plain loads with a fence behind them take less time here than loads that ask for order
// themselves. Neither way is the better one on all processors, so both are tried for a moment.
bool fencesAreFaster(bool newer);

double sine(double);
double cosine(double);
double tangent(double);
double angle(double y, double x);
double logarithm(double);       // natural
double twoToThe(double);

class Lock;
// Tells threads apart. Even, and never 0.
uint32_t self();
// For when a lock is not given back in time. Programs stop each other's threads, to look for memory
// nobody uses for example, and may stop one that holds a lock of ours. Then nobody could translate
// any more, so that thread has to go on until it gives the lock back. True if the lock is ours now.
// `seen` belongs to the caller's wait: who had the lock before, and how often it stood still.
struct Seen { uint32_t owner = 0, still = 0; };
bool rescue(Lock& lock, Seen& seen);

// The value is the thread that has it, so that this is known at any moment, and one more where
// somebody waits. Numbers of threads are even.
class Lock {
public:
    void lock() {
        const uint32_t me = self();
        uint32_t now = 0;
        if (take(now, me)) return;
        Seen seen;
        for (;;) {
            // Others may be waiting as well, so whoever waited wakes the next one.
            if (now == 0 && take(now, me | 1)) return;
            if (now == 0) continue;
            if (!(now & 1) && !take(now, now | 1)) continue;
            waitWhile(&value, now | 1);
            now = __atomic_load_n(&value, __ATOMIC_RELAXED);
            if (now && rescue(*this, seen)) return;
        }
    }
    void unlock() {
        if (__atomic_exchange_n(&value, 0, __ATOMIC_RELEASE) & 1) wake(&value);
        // Whoever let this thread go on wants it to go no further.
        const uint32_t me = self();
        while (__atomic_load_n(&held, __ATOMIC_ACQUIRE) == me) waitWhile(&held, me);
    }

private:
    friend bool rescue(Lock&, Seen&);
    bool take(uint32_t& now, uint32_t next) {
        return __atomic_compare_exchange_n(&value, &now, next, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
    }
    uint32_t value = 0, held = 0;
};

class Holding {
public:
    explicit Holding(Lock& lock) : lock(lock) { lock.lock(); }
    ~Holding() { lock.unlock(); }
    Holding(const Holding&) = delete;

private:
    Lock& lock;
};

}  // namespace cpu::system
