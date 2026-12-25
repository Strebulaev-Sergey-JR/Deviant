// Where the time of a frame goes, for the app's report: to the game, to the thread that records, to
// the chip, or to waiting for one of them. Costs next to nothing, so it is always on.
#pragma once
#include <windows.h>

#include <atomic>
#include <cstdint>

namespace gd::meter {

enum Part : uint32_t {
    Behind,  // the game waits in Present for the frames it is ahead of
    Asked,   // the game waits for what it reads back or writes over
    Paced,   // the game asked for fewer frames than the screen shows
    Idle,    // the recording thread has nothing to do
    Screen,  // the recording thread waits for a picture of the screen
    Chip,    // the recording thread waits for the chip
    Drawn,   // the chip is at work
    PARTS
};
enum Number : uint32_t { Submissions, Passes, Draws, Dispatches, Pipelines, NUMBERS };

inline std::atomic<uint64_t> parts[PARTS];  // in ticks of the clock, Drawn in nanoseconds
inline std::atomic<uint32_t> numbers[NUMBERS];

inline void count(Number n) { numbers[n].fetch_add(1, std::memory_order_relaxed); }
inline LONGLONG now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

class Span {
public:
    explicit Span(Part part) : part_(part), start_(now()) {}
    ~Span() { parts[part_].fetch_add(uint64_t(now() - start_), std::memory_order_relaxed); }
    Span(const Span&) = delete;

private:
    Part part_;
    LONGLONG start_;
};

// Called by the game's thread for each frame. Every so often it writes down how the time went.
void frame(uint32_t width, uint32_t height);

}  // namespace gd::meter
