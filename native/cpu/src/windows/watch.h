// Finds out where the time of a program goes, for the report of the app.
#pragma once
#include <cstdint>
#include <map>

#include "../cpu.h"
#include "nt.h"

namespace cpu {

#ifdef __arm64ec__
// What the translator keeps for the thread with this block of Windows, if it runs x86 code at all.
State* stateAt(const void* teb);
#endif

// The program came to an address where there is no code: tells where it was, and which calls its stack
// still holds, for what Wine's debugger says of such a crash leads nowhere.
void tellLost(const State& state);

// Now and then this looks where the two busiest threads are. That stops them for a moment, so it is done
// a few hundred times in a row and only a few times in all, once a game had the time to get going. That is
// only where a report is to say more. Without that it looks when the app says that the frames stopped.
class Watch {
public:
    Watch();
    // Whether there is anything to do this for.
    bool wanted() const { return detailed || stops[0]; }
    // For one thread, every tenth of a second. False if there is nothing to watch.
    bool look();

private:
    struct One {
        HANDLE thread = nullptr;
        const void* block = nullptr;  // what Windows keeps of it
        uint64_t before = 0;  // what it took until the round began
        uint32_t looks = 0, inCode = 0, whole = 0, loose = 0, orders = 0;
        std::map<uint64_t, uint32_t> places;
    };
    static constexpr int TIMES = 3, MOST = 2;
    uint32_t starts[TIMES] = {60, 130, 250};  // seconds
    uint32_t enough = 400, busy = 30;         // looks each time, and hundredths of one core
    uint32_t each = 10000;                    // thousandths of a second between two choices of the threads
    uint32_t turn = 0;
    int told = 0;
    bool detailed = false;               // looks by the clock, too
    WCHAR stops[220] = {};               // the file in which the app says that the frames stopped
    char stopped[16] = {};               // and what it said last
    uint64_t asked = 0;                  // when that file was last looked at
    uint32_t looksNow = 0;               // of the round that is on
    int stalls = 0;                      // rounds because the frames stopped
    bool stall = false;                  // the round that is on is one
    bool framesStopped(uint64_t now);
    uint64_t begun = 0, chosen = 0, round = 0;
    uint32_t share = 0;                  // of one core that the busiest took, in hundredths
    std::map<uint64_t, uint64_t> times;  // of each thread, what it took so far
    One ones[MOST];
    Counts last;                         // what was told of the translator before
    uint64_t lastTime = 0;

    void choose(uint64_t now);
    void lookAt(One& one);
    void tell(uint64_t now);
    void tellOfTranslator(uint64_t now);
    static void tellMost(const char* words, uint32_t looks, const std::map<uint64_t, uint32_t>& counts, size_t limit, bool places);
};

}  // namespace cpu
