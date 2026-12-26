// What the translator asks of the system it runs on. Inside Windows there is no library to rely on:
// the translator is there before all of them.
#pragma once
#include <cstddef>
#include <cstdint>

#include "cpu.h"

namespace cpu::system {

uint32_t* takeCodeRoom(size_t size);
void giveCodeRoom(uint32_t* room, size_t size);
// Full of zeros, and in memory only where it was written to. There always is some, or the program ends.
void* takeRoom(size_t size);
void giveRoom(void* room, size_t size);
// Makes part of one zeros again and gives its memory back.
void emptyRoom(void* from, size_t size);
// New code was written there: the processor may still know what it was before.
void clean(uint32_t* from, uint32_t* to);
// The same for single words here and there.
void cleanWords(uint32_t* const* words, size_t count);
// Counts up all the time.
uint64_t ticks();
// Sleeps for as long as the value is the one given, or shorter: never longer than so many thousandths of a second.
void waitWhile(const uint32_t* value, uint32_t is, uint32_t longest = 10);
// What could still be had without anybody else losing theirs, in bytes, or 0 if nobody knows.
uint64_t freeMemory();
void wake(const uint32_t* value);
void wakeAll(const uint32_t* value);

// Starts a thread for work that can wait. It leaves the fast cores to the program, where there are others.
bool startThread(void (*work)(void*), void* with);

// Moves this thread to the fastest core for as long as it exists, where that can be told.
class FastestCore {
public:
    FastestCore();
    ~FastestCore();
    FastestCore(const FastestCore&) = delete;

private:
    uint64_t before = 0;  // the cores it could use, if that was changed
};

// What this processor has.
Extras extras();
// Finds out how it keeps the order of memory at the least cost. No way is the best one on all of them,
// so each is tried for a moment. `newer` tells whether it may use the loads of ARMv8.3, and
// `extras.offsets` is taken back where those are slower with a distance.
// What each way took is told as well.
OrderCosts fastestOrder(Options& options, bool newer);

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
// `seen` belongs to the caller's wait: since when the lock has been in the hands of a thread that
// stands still.
struct Seen { uint32_t owner = 0, turn = 0; uint64_t since = 0; };
bool rescue(Lock& lock, Seen& seen);
// The owner of a lock while a handler of signals has it. That is no thread to let go on.
constexpr uint32_t PASSING = ~1u;

// The lower half of the word is the thread that has it, so that this is known at any moment, and one
// more where somebody waits. Numbers of threads are even. The upper half is who gets it next, if
// that is settled.
class Lock {
public:
    void lock() {
        const uint32_t me = self();
        uint64_t now = 0;
        if (!change(now, me)) wait(now, me);
        __atomic_store_n(&turn, turn + 1, __ATOMIC_RELAXED);
    }
    // Only if nobody has it.
    bool tryLock() { return tryLock(self()); }
    bool tryLock(uint32_t me) {
        uint64_t now = 0;
        if (!change(now, me)) return false;
        __atomic_store_n(&turn, turn + 1, __ATOMIC_RELAXED);
        return true;
    }
    void unlock() {
        uint64_t now = __atomic_load_n(&word, __ATOMIC_RELAXED);
        while (!change(now, now >> 32 ? now >> 32 | 1 : 0)) {}
        if (now >> 32) {
            // Whoever let this thread go on gets the lock from hand to hand. If another thread had it
            // in between, that could be the one that stopped this thread, and would let it go on too
            // early. And it wants this thread to go no further.
            wakeAll(half());
            const uint32_t me = self();
            while (__atomic_load_n(&held, __ATOMIC_ACQUIRE) == me) waitWhile(&held, me);
        } else if (now & 1) {
            wake(half());
        }
    }

    // Gives it back without asking anything of the system. Whoever fell asleep meanwhile looks again soon.
    void drop() {
        uint64_t now = __atomic_load_n(&word, __ATOMIC_RELAXED);
        while (!change(now, 0)) {}
    }

private:
    friend bool rescue(Lock&, Seen&);
    bool change(uint64_t& now, uint64_t next) {
        return __atomic_compare_exchange_n(&word, &now, next, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
    void wait(uint64_t now, uint32_t me) {
        // Mostly the other is done before this thread would be asleep.
        constexpr int TURNS = 200;
        for (int n = 0; n < TURNS && !(now & 1) && !(now >> 32); n++) {
            if (now == 0 && change(now, me)) return;
            asm volatile("yield");
            now = __atomic_load_n(&word, __ATOMIC_RELAXED);
        }
        Seen seen;
        for (;;) {
            // Others may be waiting as well, so whoever waited wakes the next one.
            if (now == 0 && change(now, me | 1)) return;
            if (now == 0 || (!(now & 1) && !change(now, now | 1))) continue;
            waitWhile(half(), uint32_t(now | 1));
            now = __atomic_load_n(&word, __ATOMIC_RELAXED);
            if (now && rescue(*this, seen)) return;
        }
    }
    const uint32_t* half() const { return reinterpret_cast<const uint32_t*>(&word); }

    uint64_t word = 0;
    uint32_t held = 0;  // the thread that was let go on
    uint32_t turn = 0;  // how often it was taken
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
