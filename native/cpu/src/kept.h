// Translated stretches that are kept in a file, so that the next process need not translate again.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "translator.h"

namespace cpu {

struct Kept {
    uint32_t at;
    std::vector<uint64_t> bytes;
};

uint64_t mix(uint64_t so, const void* from, size_t size);

// All that is kept of one library or program. The file is a row of batches, each written at once:
// a head, where each of its stretches is, and the stretches. Nothing in it is taken on trust. What
// is damaged counts for nothing, and a stretch is only used while the code it was made from is
// still the same.
class Book {
public:
    static constexpr uint64_t MAGIC = 0x31306B6F6F427044;  // "DpBook01"
    struct Batch {
        uint64_t magic;
        uint32_t bytes;  // with the head, a multiple of 8
        uint32_t count;
        uint64_t check;  // of what is above and of the places
    };
    struct Place {
        uint32_t at;     // from the start of the library, with the top of the x87 stack above
        uint32_t offset;  // from the start of the batch
    };
    // Behind it, in this order: marks, fixes, sites, sources and words.
    struct Record {
        uint64_t code;   // tells whether the program's code is the same
        uint64_t check;  // of all that is below
        uint32_t length;
        uint32_t words;
        uint16_t marks, fixes, sites, sources;
    };
    struct KeptSite {
        uint16_t at, branch;  // the second is 0 if there is none
        int32_t target;
    };
    struct KeptSource {
        uint32_t from, size;
    };
    Book(uint64_t base, uint64_t size) : base(base), size(size) {}

    uint64_t start() const { return base; }
    bool holds(uint64_t pc) const { return pc - base < size; }

    // Takes over what a file has, which has to stay in memory. How much of it was good.
    size_t open(const uint8_t* file, size_t bytes);
    const Record* find(uint64_t key) const;
    // Whether the program has the same there now.
    static bool same(const Record& record, uint64_t base, const Options& options);

    void add(uint64_t key, uint64_t length, const Translator& made, const uint32_t* code, size_t words, const Site* sites, size_t count, size_t firstSite, const Options& options);
    size_t waiting() const { return pendingBytes; }
    std::vector<Kept> take();
    void giveBack(std::vector<Kept> back);

    // Puts a batch together, without those that are in `known`.
    static std::vector<uint64_t> batch(const std::vector<Kept>& pending, const std::vector<uint32_t>& known);
    static bool good(const Batch& batch, const Place* places, size_t rest);

    // The parts of a record.
    static const Mark* marksOf(const Record& r) { return reinterpret_cast<const Mark*>(&r + 1); }
    static const uint64_t* fixesOf(const Record& r) { return reinterpret_cast<const uint64_t*>(marksOf(r) + r.marks); }
    static const KeptSite* sitesOf(const Record& r) { return reinterpret_cast<const KeptSite*>(fixesOf(r) + r.fixes); }
    static const KeptSource* sourcesOf(const Record& r) { return reinterpret_cast<const KeptSource*>(sitesOf(r) + r.sites); }
    static const uint32_t* wordsOf(const Record& r) { return reinterpret_cast<const uint32_t*>(sourcesOf(r) + r.sources); }
    static size_t sizeOf(const Record& r) {
        return sizeof(Record) + 8 * (size_t(r.marks) + r.fixes + r.sites + r.sources) + (size_t(r.words) * 4 + 7) / 8 * 8;
    }

    // A fix in 64 bits.
    static uint64_t pack(uint32_t word, Fix::Kind kind, int64_t value) { return uint64_t(value) << 24 | uint64_t(kind) << 16 | word; }

private:
    struct Known {
        uint32_t at;
        uint32_t room;  // up to the end of its batch
        const Record* record;
    };

    uint32_t placeOf(uint64_t key) const;
    Known& slot(uint32_t at);
    const Known& slot(uint32_t at) const { return const_cast<Book*>(this)->slot(at); }

    const uint64_t base, size;
    std::vector<Known> known;  // a table with a power of two of places
    std::vector<Kept> pending;
    size_t pendingBytes = 0;
};

}  // namespace cpu
