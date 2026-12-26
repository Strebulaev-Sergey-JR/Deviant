// Remembers from one run to the next which parts of programs and libraries were used.
#pragma once
#include <cstdint>
#include <map>
#include <vector>

#include "../cpu.h"
#include "modules.h"

namespace cpu {

// For each module there is a file with the places where the program came to a stretch of code, in the
// order it first did. Only these are kept and not what they were translated to: that takes no longer
// than reading it would, needs far more room, and holds good for one address in memory alone. A place
// that is wrong does no harm, since whatever is there now is what gets translated.
class Places {
public:
    // All of this is for one thread.
    size_t likely(Ran* places, size_t most);
    void ran(const Ran* places, size_t count);

private:
    struct Known {
        std::vector<uint32_t> inOrder;  // until they were asked for
        std::vector<uint32_t> sorted;
        std::vector<uint32_t> added;
    };
    std::map<uint64_t, Known> known;  // by the identity of the module
    std::vector<uint32_t> now;        // of the one whose turn it is
    size_t next = 0;
    uint64_t base = 0, size = 0;

    Known& of(uint64_t identity);
};

}  // namespace cpu
