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
constexpr size_t OWN_MOST = 512;         // larger pieces are always taken from the pages for all
constexpr u32 BATCH = 32;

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
// A batch of methods being compiled takes many pages and then gives all of them back. So many are kept as
// they are for the next one. Of the others the system takes back the memory, but for the start of each,
// where they are linked together.
constexpr size_t SPARE = 16, LINK = 4096;
constinit Piece* emptied = nullptr;      // those others, held by `whole`
constinit size_t spare = 0;              // how many are kept, held by `whole`

void* takeFrom(Kind& kind) { Piece* const piece = kind.back; if (piece) kind.back = piece->next; return piece; }
void giveTo(Kind& kind, void* at) {
    const Held held(kind.held);
    auto* const piece = static_cast<Piece*>(at);
    piece->next = kind.back;
    kind.back = piece;
}

// Of each size a thread keeps a few pieces to itself, which it takes and gives without a lock.
struct Own { Piece* back[OWN_MOST / STEP + 1]; u32 count[OWN_MOST / STEP + 1]; };
constinit thread_local Own own{};

void* fresh(Kind& kind, size_t number) {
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

void* take(size_t size) {
    const size_t number = (size + STEP - 1) / STEP;
    Kind& kind = kinds[number];
    if (number > OWN_MOST / STEP) {
        const Held held(kind.held);
        return fresh(kind, number);
    }
    Piece*& back = own.back[number];
    if (!back) {
        const Held held(kind.held);
        for (u32 n = 0; n < BATCH; n++) {
            auto* const piece = static_cast<Piece*>(fresh(kind, number));
            piece->next = back;
            back = piece;
        }
        own.count[number] = BATCH;
    }
    Piece* const piece = back;
    back = piece->next;
    own.count[number]--;
    return piece;
}

// Gives back so many of the thread's own.
void leave(size_t number, u32 count) {
    Kind& kind = kinds[number];
    const Held held(kind.held);
    for (; count; count--) {
        Piece* const piece = own.back[number];
        own.back[number] = piece->next;
        own.count[number]--;
        piece->next = kind.back;
        kind.back = piece;
    }
}

void give(size_t number, void* at) {
    if (number > OWN_MOST / STEP) return giveTo(kinds[number], at);
    auto* const piece = static_cast<Piece*>(at);
    piece->next = own.back[number];
    own.back[number] = piece;
    if (++own.count[number] == BATCH * 2) leave(number, BATCH);
}

} // namespace

void* takePage() {
    const Held held(whole.held);
    if (void* const page = takeFrom(whole)) {
        spare--;
        return page;
    }
    if (Piece* const page = emptied) {
        emptied = page->next;
        return page;
    }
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
void givePage(void* page) {
    auto* const piece = static_cast<Piece*>(page);
    {
        const Held held(whole.held);
        if (spare < SPARE) {
            spare++;
            piece->next = whole.back;
            whole.back = piece;
            return;
        }
    }
    // Not while others wait: the system takes its time.
    sys::giveBack(static_cast<u8*>(page) + LINK, PAGE - LINK);
    const Held held(whole.held);
    piece->next = emptied;
    emptied = piece;
}
void leavePool() { for (size_t number = 1; number <= OWN_MOST / STEP; number++) if (own.count[number]) leave(number, own.count[number]); }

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
    clr::give(*reinterpret_cast<const size_t*>(page), at);
}
void operator delete(void* at, size_t) noexcept { operator delete(at); }
void* operator new[](size_t size) { return operator new(size); }
void operator delete[](void* at) noexcept { operator delete(at); }
void operator delete[](void* at, size_t) noexcept { operator delete(at); }
