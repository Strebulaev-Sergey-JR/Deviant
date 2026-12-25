// What programs and libraries tell about their own code.
#pragma once
#include <cstdint>
#include <map>
#include <vector>

#include "../system.h"

namespace cpu {

// Compilers may list which loads and stores of a program other threads must see in order, so that
// translators need not take care of all the others. Not every part of a program has such a list.
class Modules {
public:
    // Sets the bit of each byte after `from` that no order matters for. All of that is code of a
    // program or library.
    void free(uint64_t from, uint64_t to, uint64_t* bits);
    // Whether that address lies in a part of the same module as `pc` that nobody can write to.
    bool isConstant(uint64_t pc, uint64_t address);
    // Something else may be there from now on.
    void drop(uint64_t from, uint64_t size);

    // A module, and what tells it from all others, also in another run.
    struct Found { uint64_t base, size, identity; };
    // The next of those that were not there before.
    bool next(Found& found);
    // The one that an address belongs to.
    bool at(uint64_t address, Found& found);
    const uint32_t* news() const { return &count; }  // how many there were so far

private:
    struct Range { uint32_t from, to; };
    struct Module {
        uint64_t size = 0, identity = 0;
        std::vector<Range> constant;   // parts that cannot be written
        std::vector<Range> covered;    // code that the list speaks for, in order
        std::vector<uint32_t> listed;  // the instructions that need order, in order
    };
    system::Lock lock;
    std::map<uint64_t, Module> modules;  // by where they start
    std::vector<Found> found;
    uint32_t count = 0;

    const Module* find(uint64_t address, uint64_t& base);
    void read(uint64_t base, Module& module) const;
};

}  // namespace cpu
