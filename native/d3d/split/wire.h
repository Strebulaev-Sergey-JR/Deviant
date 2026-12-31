// What the two halves have in common. For a 32-bit game on a phone the engine is code of the phone's own
// processor, d3dnative.dll. In the game itself there are only fronts: small objects with the methods it
// calls. All that lies in memory here is seen by both halves, the same for either: numbers of 32 bits,
// and addresses below 4 GB.
#pragma once
#include "lists.h"

#include <atomic>

namespace gd::split {

// Commands wait in a line until there are many, or until the game wants to know something. One line
// belongs to a device of Direct3D 9, or to the immediate context of 11.
constexpr uint32_t LINE_WORDS = 8 << 10;

struct Line {
    std::atomic<uint32_t> used;    // words
    uint32_t done;                 // of these, carried out
    std::atomic<uint32_t> released;  // fronts nobody holds any more, that a waiting command may still name
    uint32_t guarded;              // whether several threads use it
    std::atomic<uint32_t> owner;   // the thread that has it for itself,
    uint32_t depth;                // and how often
    std::atomic<uint32_t> fronts;  // of all kinds, whose commands go in here
    uint32_t adapter;              // the game's IDXGIAdapter the device was made for
    // A command is the number of its method and how many words follow, then the arguments, and then
    // whatever they point to.
    uint32_t words[LINE_WORDS];
};

struct Front {
    uint32_t methods;            // where the game looks up what to call
    std::atomic<uint32_t> refs;  // the game's own; the highest bit is set for one that is to go
    uint64_t object;             // of the engine, which it holds once for all of the game's references
    uint32_t line;
    uint16_t family;
    uint16_t locks;              // of a buffer of Direct3D 9, that the game has not undone yet
    uint32_t owner;              // the front that counts for this one, as a texture does for its surfaces
    uint32_t next;               // among those that nobody holds any more
    uint32_t extra;              // what only the game's half knows of it
    uint32_t inside, sibling;    // the first of those this one counts for, and the next with the same owner
    // Of a buffer:
    uint32_t size;               // in bytes
    uint32_t dynamic;            // whether the game writes it again and again
    uint32_t place;              // where the chip will read it, as far as the game's half knows
    uint32_t copy;               // what the game writes into instead, when it is small
};
constexpr uint32_t TO_GO = 1u << 31;

// What takes commands or has a window goes at once when the game lets go of it, whatever still waits.
constexpr bool takesCommands(Family f) {
    return f == Family::Context11 || f == Family::Device10 || f == Family::Device9 || f == Family::SwapChain9 || f == Family::Device8 || f == Family::SwapChain8;
}
constexpr bool goesAtOnce(Family f) { return takesCommands(f) || f == Family::Device11 || f == Family::SwapChain11; }

static_assert(sizeof(Line) == 32 + 4 * LINE_WORDS && sizeof(Front) == 64);

template <class T>
T* at(uint32_t address) {
    return reinterpret_cast<T*>(static_cast<uintptr_t>(address));
}
inline uint32_t addressOf(const volatile void* p) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)); }

// A line that several threads use belongs to one of them at a time.
class Turn {
public:
    explicit Turn(Line* line) : line_(line && line->guarded ? line : nullptr) {
        if (line_) take(*line_);
    }
    ~Turn() {
        if (line_) leave(*line_);
    }
    Turn(const Turn&) = delete;

    static void take(Line& line) {
        const uint32_t self = GetCurrentThreadId();
        if (line.owner.load(std::memory_order_relaxed) != self) {
            uint32_t nobody = 0;
            for (int tried = 0; !line.owner.compare_exchange_weak(nobody, self, std::memory_order_acquire, std::memory_order_relaxed); tried++) {
                nobody = 0;
                if (tried > 64) Sleep(tried > 256);
            }
        }
        line.depth++;
    }
    static void leave(Line& line) {
        if (line.owner.load(std::memory_order_relaxed) != GetCurrentThreadId() || --line.depth) return;
        line.owner.store(0, std::memory_order_release);
    }

private:
    Line* const line_;
};

// ---- From the game to the engine ----

// The third of the four tables that Windows has for system calls is not used by anybody. The patched
// wow64.dll puts there what d3dnative.dll exports under this name.
constexpr uint32_t SYSTEM_CALL = 0x2000;
#define GD_TABLE_NAME "sdwhd3dnative"

struct Call {
    uint32_t method;
    uint32_t words;    // where the arguments are, the front first
    uint32_t result;   // where 64 bits of it go
};

struct Connect {
    uint32_t version;
    uint32_t question;               // the variable that holds the address of what answers questions
    uint32_t methods[FAMILIES + 1];  // of each kind of front, 0 for those the library at hand has none of
    uint32_t window;                 // one that is never shown, to try out whether pictures can be shown in such
};
// The two are always built together; a pair that does not fit is not used.
constexpr uint32_t VERSION = ALL_METHODS * 1000003u + sizeof(Front) * 257 + LINE_WORDS + sizeof(Connect) * 8191;
// The last of these is for a context that records: none of its commands go into the line.
constexpr uint32_t RECORDS = FAMILIES;

// ---- From the engine to the game ----

// Windows belong to the game's half: only there is the user32.dll that knows them. The engine names the
// function it needs.
#define GD_ASKED(X)                                                                                                                     \
    X(IsWindow) X(GetClientRect) X(GetWindowRect) X(EnumDisplaySettingsW) X(ChangeDisplaySettingsExW) X(GetMonitorInfoW)                \
    X(MonitorFromWindow) X(MonitorFromPoint) X(GetWindowLongW) X(SetWindowLongW) X(SetWindowPos) X(AdjustWindowRectEx) X(GetMenu)       \
    X(GetSystemMetrics) X(CreateIconIndirect) X(DestroyCursor) X(SetCursor) X(GetCursor) X(GetCursorPos) X(SetCursorPos) X(CreateBitmap) \
    X(CreateCompatibleDC) X(CreateDIBSection) X(SelectObject) X(DeleteObject) X(DeleteDC) X(GdiFlush) X(GetEnvironmentVariableA)

enum class Asked : uint32_t {
#define X(name) name,
    GD_ASKED(X)
#undef X
};

struct Question {
    uint32_t function;
    uint32_t count;
    uint32_t arguments[10];
    uint32_t answer;
};

}  // namespace gd::split
