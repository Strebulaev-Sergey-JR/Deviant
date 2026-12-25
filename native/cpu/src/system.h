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
// Sleeps for as long as the value is the one given, or a little shorter.
void waitWhile(const uint32_t* value, uint32_t is);
void wake(const uint32_t* value);

double sine(double);
double cosine(double);
double tangent(double);
double angle(double y, double x);
double logarithm(double);       // natural
double twoToThe(double);

class Lock {
public:
    void lock() {
        uint32_t free = 0;
        if (__atomic_compare_exchange_n(&value, &free, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
        while (__atomic_exchange_n(&value, 2, __ATOMIC_ACQUIRE)) waitWhile(&value, 2);
    }
    void unlock() {
        if (__atomic_exchange_n(&value, 0, __ATOMIC_RELEASE) == 2) wake(&value);
    }

private:
    uint32_t value = 0;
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
