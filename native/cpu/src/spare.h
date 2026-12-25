// Things that are needed again and again while translating, and never cost a call for memory once
// there are enough of them.
#pragma once
#include <memory>
#include <new>
#include <type_traits>
#include <vector>

namespace cpu {

// Things that keep their place in memory until all of them are done with.
template <typename T>
class Pool {
public:
    size_t size() const { return count; }
    T& operator[](size_t n) { return *all[n]; }
    const T& operator[](size_t n) const { return *all[n]; }
    T& add() {
        if (count == all.size()) all.push_back(std::make_unique<T>());
        else *all[count] = T();
        return *all[count++];
    }
    void clear() { count = 0; }

private:
    std::vector<std::unique_ptr<T>> all;
    size_t count = 0;
};

// Something to do later, with all that it needs for that.
class Action {
public:
    Action() = default;
    template <typename F>
    Action(const F& what) : call([](const void* room) { (*static_cast<const F*>(room))(); }) {
        static_assert(sizeof(F) <= sizeof(room) && std::is_trivially_copyable_v<F>);
        new (room) F(what);
    }
    void operator()() const { call(room); }

private:
    void (*call)(const void*) = nullptr;
    alignas(16) unsigned char room[128];
};

}  // namespace cpu
