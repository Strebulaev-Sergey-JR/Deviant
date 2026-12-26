// Notices when a program changes code of its own that was translated already. A page with such code
// is made read-only, and the first write to it brings the program here.
#pragma once
#include <cstdint>
#include <map>
#include <vector>

#include "../cpu.h"
#include "../system.h"

namespace cpu {

class Pages {
public:
    // `foreign` tells which pages have code for the processor itself, or is none.
    explicit Pages(bool (*foreign)(void*, uint64_t)) : foreign(foreign) {}
    // Copies code that is about to be translated: how many bytes could be read. A `guess` is a look at
    // where a jump leads that the program may never take. It may lead anywhere, into numbers as well as
    // into our own memory, and what is written there must not be kept from being written. The same holds
    // for all pages behind the first one: those with code in them are watched once `care` is asked.
    size_t read(uint64_t from, uint8_t* to, size_t count, bool guess = false);
    // How code there may change, once it was read.
    Care care(uint64_t address);
    // After a failed write. True if the page was only kept from being written because of its code:
    // it can be written now. Nobody may get into what was translated from it without another look
    // from before that on, since other threads can write there at once, and nobody hears of it.
    bool release(uint64_t address);
    // The program itself is about to change what is there, or how it may be used.
    void drop(uint64_t from, uint64_t size);
    // How the pages may be used is about to change, or has changed. What is made read-only in between
    // may become writable without anybody saying so, so until then they count as loose.
    void change(uint64_t from, uint64_t size, bool done);

    static constexpr uint64_t SIZE = 0x1000;

private:
    // Fixed ones cannot be written anyway. Open ones were watched until they were written, and are
    // again as soon as somebody reads code there. Loose ones are written so often that hearing of it
    // each time costs more than code that looks after itself. That is so while a runtime fills the
    // page or changes calls all over it, and mostly over soon, so after a while they get another try.
    enum Kind : uint8_t { Fixed, Watched, Open, Loose };
    struct Page {
        Kind kind;
        bool file;            // it belongs to a program or library
        uint8_t left;         // so many writes may still follow each other
        uint8_t tries;        // how often it was loose lately
        uint32_t protection;  // as the program knows it
        uint32_t since;       // when `left` was counted last, or when it became loose
    };
    bool (*const foreign)(void*, uint64_t);
    system::Lock lock;
    std::map<uint64_t, Page> pages;
    // Mostly it is about the same page as before.
    uint64_t lastAsked = ~0ull;
    Page* last = nullptr;
    struct Change { uint64_t from, to; };
    std::vector<Change> changes;
    Page changing = {Loose, false, 0, 0, 0, 0};

    Page* known(uint64_t page);
    const Page* find(uint64_t page, bool guess = false);
};

}  // namespace cpu
