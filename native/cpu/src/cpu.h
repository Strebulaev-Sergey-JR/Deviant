// Runs x86 programs on a 64-bit ARM processor by turning their code into ARM code, a stretch at a time.
//
// Registers of the program live in registers of the processor for good, so nothing is loaded or
// stored between stretches. The places chosen are those that Windows expects on ARM for programs
// of the x64 kind (ARM64EC), so that code of both kinds can call each other.
//
// Flags live in the processor's own flags. The carry is kept the way ARM leaves it after a
// subtraction, which is the opposite of x86, since comparisons are what most flags come from.
// Flags that nobody looks at before they change again are never worked out.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>

namespace cpu {

enum class Stop : uint32_t {
    None, Link, Lookup,  // seen only by the runner itself
    Finished,            // came to the address that the caller named
    Breakpoint, Interrupt, Syscall, Trap, DivideError,
    Unknown,             // an instruction that is not known, or code that cannot be read
    Full,                // no room for more translated code
};

// A thread of the program while none of its code runs.
struct alignas(16) State {
    uint64_t gpr[16] = {};  // in the order x86 numbers them
    uint64_t pc = 0;
    uint64_t address = 0;
    uint32_t nzcv = 1u << 29;
    Stop stop = Stop::None;
    uint64_t parity = 1;  // a value whose lowest byte tells the parity flag
    uint64_t adjust = 0;  // a value whose bit 4 is the adjust flag
    uint64_t link = 0;
    uint64_t segment[2] = {};  // where FS and GS start
    void* table = nullptr;
    int32_t direction = 1;
    uint32_t fault = 0;
    uint64_t argument[3] = {};  // for helpers, with what they give back
    uint64_t result = 0;
    uint32_t top = 0;            // of the x87 stack
    uint32_t status = 0;         // of the x87 unit, without the top
    uint32_t control = 0x37F;    // of the x87 unit
    uint32_t vectorControl = 0x1F80;  // MXCSR
    uint64_t rounding = 0;       // the same as the processor has it
    alignas(16) uint8_t operand[16] = {};  // for helpers
    alignas(16) uint8_t vector[16][16] = {};
    uint64_t media[8] = {};  // the numbers of the x87 unit as doubles, or those of MMX

    uint32_t flags() const;  // as x86 keeps them
    void setFlags(uint32_t flags);
    void setVectorControl(uint32_t control);  // MXCSR
};

struct Options {
    bool wide = false;    // 64-bit code
    bool newer = false;   // the processor has the loads of ARMv8.3 that ask for no more order than x86
    bool strict = true;   // other threads see memory change in the order x86 promises
    size_t room = 128u << 20;  // a direct jump reaches no further
    // Reads the program's code: how many bytes there were of those asked for.
    size_t (*read)(void* context, uint64_t from, uint8_t* to, size_t count) = nullptr;
    void* context = nullptr;
};

struct Counts {
    uint64_t blocks = 0, instructions = 0, words = 0;
};

class Machine {
public:
    explicit Machine(const Options& options);
    ~Machine();
    bool ready() const;

    // Runs until something happens that the translated code cannot deal with by itself. `state.pc`
    // is then the instruction it happened at, or the next one for Breakpoint, Interrupt and Syscall.
    Stop run(State& state, uint64_t finish);

    // For when the processor stops inside translated code. `at` is where it stopped.
    bool holds(const void* at) const;
    // Which instruction of the program that was. Its registers are in their places as always.
    uint64_t instructionAt(const void* at);
    // Replaces an ordered load or store that cannot work at the address it was given. If this
    // gives back true, the thread can go on from the same place.
    bool unaligned(void* at);

    // The program's code there has changed.
    void forget(State& state, uint64_t from, uint64_t size);
    Counts counts() const;

private:
    struct Parts;
    std::unique_ptr<Parts> parts;
};

}  // namespace cpu
