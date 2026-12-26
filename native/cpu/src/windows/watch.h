// Finds out where the time of a program goes, for the report of the app.
#pragma once
#include <cstdint>
#include <map>

#include "nt.h"

namespace cpu {

// Now and then this looks where the busiest thread is. That stops it for a moment, so it is done a few
// hundred times in a row and only a few times in all, once a game had the time to get going.
class Watch {
public:
    Watch();
    // For one thread, every tenth of a second. False if there is nothing to watch.
    bool look();

private:
    static constexpr int TIMES = 3;
    uint32_t starts[TIMES] = {60, 130, 250};  // seconds
    uint32_t enough = 250, busy = 30;         // looks each time, and hundredths of one core
    uint32_t each = 10000;                    // thousandths of a second between two choices of the thread
    int told = 0;
    uint64_t begun = 0, chosen = 0;
    HANDLE thread = nullptr;             // the busiest
    uint32_t share = 0;                  // of one core that it took, in hundredths
    std::map<uint64_t, uint64_t> times;  // of each thread, what it took so far

    uint32_t looks = 0, inCode = 0, whole = 0, loose = 0, orders = 0;
    std::map<uint64_t, uint32_t> places;

    void choose(uint64_t now);
    void lookOnce();
    void tell();
};

}  // namespace cpu
