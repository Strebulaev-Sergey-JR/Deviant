// The system for the tests, which run without Windows.
#ifdef __linux__
#include <linux/futex.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <thread>

#include "system.h"

namespace cpu::system {

uint32_t* takeCodeRoom(size_t size) {
    // Every other one lies near the program of the tests, as it does in Windows, and the rest far away.
    static uint32_t rooms = 0;
    void* const wish = __atomic_fetch_add(&rooms, 1, __ATOMIC_RELAXED) % 2 ? nullptr : reinterpret_cast<void*>(0x90000000);
    void* const at = mmap(wish, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return at == MAP_FAILED ? nullptr : static_cast<uint32_t*>(at);
}

void giveCodeRoom(uint32_t* room, size_t size) { munmap(room, size); }

void* takeRoom(size_t size) {
    void* const at = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (at == MAP_FAILED) abort();
    return at;
}
void giveRoom(void* room, size_t size) { munmap(room, size); }
void emptyRoom(void* from, size_t size) { madvise(from, size, MADV_DONTNEED); }

void clean(uint32_t* from, uint32_t* to) { __builtin___clear_cache(reinterpret_cast<char*>(from), reinterpret_cast<char*>(to)); }

void cleanWords(uint32_t* const* words, size_t count) { for (size_t n = 0; n < count; n++) clean(words[n], words[n] + 1); }

uint64_t ticks() { return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()); }
uint64_t freeMemory() { return uint64_t(sysconf(_SC_AVPHYS_PAGES)) * uint64_t(sysconf(_SC_PAGESIZE)); }

void waitWhile(const uint32_t* value, uint32_t is, uint32_t longest) {
    const timespec time = {longest / 1000, long(longest % 1000) * 1000000};
    syscall(SYS_futex, value, FUTEX_WAIT_PRIVATE, is, &time, nullptr, 0);
}
void wakeAll(const uint32_t* value) { syscall(SYS_futex, value, FUTEX_WAKE_PRIVATE, 1 << 30, nullptr, nullptr, 0); }
void wake(const uint32_t* value) { syscall(SYS_futex, value, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0); }

bool startThread(void (*work)(void*), void* with) {
    std::thread(work, with).detach();
    return true;
}

// Here one core is like another.
FastestCore::FastestCore() {}
FastestCore::~FastestCore() {}

uint32_t self() {
    static thread_local const uint32_t number = uint32_t(syscall(SYS_gettid)) << 1;
    return number;
}
bool rescue(Lock&, Seen&) { return false; }

double sine(double x) { return std::sin(x); }
double cosine(double x) { return std::cos(x); }
double tangent(double x) { return std::tan(x); }
double angle(double y, double x) { return std::atan2(y, x); }
double logarithm(double x) { return std::log(x); }
double twoToThe(double x) { return std::exp2(x); }

}  // namespace cpu::system
#endif
