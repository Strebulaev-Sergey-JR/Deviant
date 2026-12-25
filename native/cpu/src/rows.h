// Lists that only take the memory they need. They are as long as a program is large, so none ever
// moves to a larger place, which would take up the old one, the new one and what it has to spare.
#pragma once
#include <utility>
#include <vector>

#include "system.h"

namespace cpu {

// A row that grows. It lies in pieces, each in memory only as far as it was written to.
template <typename T>
class Row {
public:
    Row() = default;
    Row(const Row&) = delete;
    ~Row() { clear(); }

    size_t size() const { return count; }
    T& operator[](size_t n) { return pieces[n >> BITS][n & (EACH - 1)]; }
    const T& operator[](size_t n) const { return pieces[n >> BITS][n & (EACH - 1)]; }
    void add(const T& value) {
        if (count >> BITS == pieces.size()) pieces.push_back(static_cast<T*>(system::takeRoom(EACH * sizeof(T))));
        (*this)[count++] = value;
    }
    void clear() {
        for (T* piece : pieces) system::giveRoom(piece, EACH * sizeof(T));
        pieces.clear();
        count = 0;
    }

private:
    static constexpr int bitsFor(size_t size) {
        int bits = 0;
        while (size << (bits + 1) <= 256 * 1024) bits++;
        return bits;
    }
    static constexpr int BITS = bitsFor(sizeof(T));
    static constexpr size_t EACH = size_t(1) << BITS;

    std::vector<T*> pieces;
    size_t count = 0;
};

// One of a fixed length, full of zeros at first.
template <typename T>
class Fixed {
public:
    Fixed() = default;
    explicit Fixed(size_t length) : first(static_cast<T*>(system::takeRoom(length * sizeof(T)))), length(length) {}
    Fixed(Fixed&& other) noexcept : first(other.first), length(other.length) { other.first = nullptr, other.length = 0; }
    Fixed& operator=(Fixed&& other) noexcept {
        std::swap(first, other.first);
        std::swap(length, other.length);
        return *this;
    }
    ~Fixed() { if (first) system::giveRoom(first, length * sizeof(T)); }

    size_t size() const { return length; }
    T* get() const { return first; }
    T& operator[](size_t n) const { return first[n]; }
    // Zeros again, but for the beginning. Others may be reading it.
    void empty() {
        constexpr size_t KEPT = 64 * 1024;
        if (length * sizeof(T) > KEPT) system::emptyRoom(reinterpret_cast<char*>(first) + KEPT, length * sizeof(T) - KEPT);
    }

private:
    T* first = nullptr;
    size_t length = 0;
};

}  // namespace cpu
