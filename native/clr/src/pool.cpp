// Memory for everything C++ asks for in small pieces, and it asks for very many. The system's heap
// has a head in front of each, and what was given back lies scattered between what is still in use:
// under Wine that came to twice the memory. Here pieces of one size share a page, and have no head.
#include <cstdlib>
#include <new>
#include <thread>

#include "pool.h"
#include "system.h"

namespace clr {

namespace {

constexpr size_t STEP = 16, MOST = 2048, AT_ONCE = 1 << 20;

class Held {
public:
    explicit Held(std::atomic_flag& flag) : flag_(flag) { while (flag_.test_and_set(std::memory_order_acquire)) std::this_thread::yield(); }
    ~Held() { flag_.clear(std::memory_order_release); }
    Held(const Held&) = delete;
private:
    std::atomic_flag& flag_;
};

struct Piece { Piece* next; };
struct Kind {
    std::atomic_flag held;
    Piece* back = nullptr;               // what was given back
    u8 *at = nullptr, *end = nullptr;    // what was never used, of the last page
};
constinit Kind kinds[MOST / STEP + 1];
constinit Kind whole;                    // pages

void* takeFrom(Kind& kind) { Piece* const piece = kind.back; if (piece) kind.back = piece->next; return piece; }
void giveTo(Kind& kind, void* at) {
    const Held held(kind.held);
    auto* const piece = static_cast<Piece*>(at);
    piece->next = kind.back;
    kind.back = piece;
}

void* take(size_t size) {
    const size_t number = (size + STEP - 1) / STEP;
    Kind& kind = kinds[number];
    const Held held(kind.held);
    if (void* const piece = takeFrom(kind)) return piece;
    if (size_t(kind.end - kind.at) < number * STEP) {
        kind.at = static_cast<u8*>(takePage());
        kind.end = kind.at + PAGE;
        // The page says of what size its pieces are.
        *reinterpret_cast<size_t*>(kind.at) = number;
        kind.at += STEP;
    }
    u8* const piece = kind.at;
    kind.at += number * STEP;
    return piece;
}

} // namespace

void* takePage() {
    const Held held(whole.held);
    if (void* const page = takeFrom(whole)) return page;
    if (whole.at == whole.end) {
        if (!sys::reserveAll()) fatal("there are no addresses left");
        if (!whole.at) whole.at = whole.end = sys::poolStart();
        if (whole.end + AT_ONCE > sys::poolEnd() || !sys::commit(whole.end, AT_ONCE)) fatal("no memory left for the engine itself");
        whole.end += AT_ONCE;
    }
    u8* const page = whole.at;
    whole.at += PAGE;
    return page;
}
void givePage(void* page) { giveTo(whole, page); }

} // namespace clr

void* operator new(size_t size) {
    if (size <= clr::MOST) return clr::take(size ? size : 1);
    void* const at = malloc(size);
    if (!at) clr::fatal("no memory left for %zu bytes", size);
    return at;
}
void operator delete(void* at) noexcept {
    if (!at) return;
    if (!clr::whole.at || at < clr::sys::poolStart() || at >= clr::sys::poolEnd()) return free(at);
    const uintptr_t page = uintptr_t(at) & ~uintptr_t(clr::PAGE - 1);
    clr::giveTo(clr::kinds[*reinterpret_cast<const size_t*>(page)], at);
}
void operator delete(void* at, size_t) noexcept { operator delete(at); }
void* operator new[](size_t size) { return operator new(size); }
void operator delete[](void* at) noexcept { operator delete(at); }
void operator delete[](void* at, size_t) noexcept { operator delete(at); }
