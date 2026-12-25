// Notices when a program changes code of its own that was translated already. A page with such code
// is made read-only, and the first write to it brings the program here.
#pragma once
#include <cstdint>
#include <map>
#include <vector>

#include "../system.h"

namespace cpu {

class Pages {
public:
    // Copies code that is about to be translated: how many bytes could be read.
    size_t read(uint64_t from, uint8_t* to, size_t count);
    // After a failed write. True if the page was only kept from being written because of its code:
    // it can be written now. What was translated from it has to be forgotten before that, since other
    // threads can write there at once, and nobody hears of it.
    bool release(uint64_t address);
    // The program itself is about to change what is there, or how it may be used.
    void drop(uint64_t from, uint64_t size);
    // How the pages may be used is about to change, or has changed. What is made read-only in between
    // may become writable without anybody saying so, so until then they count as loose.
    void change(uint64_t from, uint64_t size, bool done);
    // Pages that are written all the time are left alone, and their code has to look after itself.
    bool isLoose(uint64_t address);

    static constexpr uint64_t SIZE = 0x1000;

private:
    enum Kind : uint8_t { Fixed, Watched, Loose };
    struct Page {
        Kind kind;
        uint8_t times;
        uint32_t protection;
    };
    system::Lock lock;
    std::map<uint64_t, Page> pages;
    struct Change { uint64_t from, to; };
    std::vector<Change> changes;
    Page changing = {Loose, 0, 0};

    const Page* find(uint64_t page);
};

}  // namespace cpu
