#include "kept.h"

#include <algorithm>
#include <cstring>

namespace cpu {

namespace {

constexpr uint32_t NONE = ~0u;
constexpr int TOP_BITS = 29;  // where the top of the x87 stack starts in a place

uint64_t programHash(const Book::KeptSource* sources, size_t count, uint64_t base, const Options& options, bool& all) {
    uint64_t so = count;
    all = true;
    for (size_t n = 0; n < count; n++) {
        uint8_t bytes[256];
        for (uint32_t done = 0; done < sources[n].size;) {
            const size_t part = std::min<size_t>(sources[n].size - done, sizeof(bytes));
            if (options.read(options.context, base + sources[n].from + done, bytes, part) != part) {
                all = false;
                return 0;
            }
            so = mix(so, bytes, part);
            done += uint32_t(part);
        }
    }
    return so;
}

uint64_t checkOf(const Book::Record& r) {
    return mix(uint64_t(r.length) << 32 | r.words, &r + 1, Book::sizeOf(r) - sizeof(Book::Record));
}

}  // namespace

uint64_t mix(uint64_t so, const void* from, size_t size) {
    const auto* at = static_cast<const uint8_t*>(from);
    const auto add = [&](uint64_t value) {
        so = (so ^ value) * HASH;
        so ^= so >> 32;
    };
    for (; size >= 8; size -= 8, at += 8) {
        uint64_t value;
        memcpy(&value, at, 8);
        add(value);
    }
    uint64_t rest = size + 1;
    for (size_t n = 0; n < size; n++) rest = rest << 8 | at[n];
    add(rest);
    return so;
}

uint32_t Book::placeOf(uint64_t key) const {
    const uint64_t top = key >> Translator::TOP_AT, from = (key & ((1ull << Translator::TOP_AT) - 1)) - base;
    return from < std::min<uint64_t>(size, 1u << TOP_BITS) ? uint32_t(from | top << TOP_BITS) : NONE;
}

Book::Known& Book::slot(uint32_t at) {
    size_t n = size_t(at * HASH >> 32) & (known.size() - 1);
    while (known[n].record && known[n].at != at) n = (n + 1) & (known.size() - 1);
    return known[n];
}

bool Book::good(const Batch& batch, const Place* places, size_t rest) {
    return batch.magic == MAGIC && batch.bytes <= rest && batch.bytes >= sizeof(Batch) && batch.count <= (batch.bytes - sizeof(Batch)) / sizeof(Place) &&
        batch.check == mix(uint64_t(batch.bytes) << 32 | batch.count, places, batch.count * sizeof(Place));
}

size_t Book::open(const uint8_t* file, size_t bytes) {
    size_t done = 0, count = 0;
    const auto each = [&](const auto& take) {
        for (done = 0; bytes - done >= sizeof(Batch);) {
            const auto* const batch = reinterpret_cast<const Batch*>(file + done);
            const auto* const places = reinterpret_cast<const Place*>(batch + 1);
            if (batch->magic != MAGIC || batch->bytes % 8 || !good(*batch, places, bytes - done)) break;
            for (uint32_t n = 0; n < batch->count; n++) {
                const uint32_t offset = places[n].offset;
                if (offset % 8 == 0 && batch->bytes >= sizeof(Record) && offset <= batch->bytes - sizeof(Record)) take(places[n].at, file + done + offset, batch->bytes - offset);
            }
            done += batch->bytes;
        }
    };
    each([&](uint32_t, const uint8_t*, uint32_t) { count++; });
    if (!count) return done;
    size_t places = 64;
    while (places < count * 2) places *= 2;
    known.assign(places, Known{NONE, 0, nullptr});
    each([&](uint32_t at, const uint8_t* record, uint32_t room) { slot(at) = {at, room, reinterpret_cast<const Record*>(record)}; });
    return done;
}

const Book::Record* Book::find(uint64_t key) const {
    if (known.empty()) return nullptr;
    const uint32_t at = placeOf(key);
    if (at == NONE) return nullptr;
    const Known& k = slot(at);
    // The part of the file with it is looked at only now.
    if (!k.record || !k.record->words || k.record->words > 0xFFFF || sizeOf(*k.record) > k.room || k.record->check != checkOf(*k.record)) return nullptr;
    return k.record;
}

bool Book::same(const Record& record, uint64_t base, const Options& options) {
    bool all;
    return programHash(sourcesOf(record), record.sources, base, options, all) == record.code && all;
}

void Book::add(uint64_t key, uint64_t length, const Translator& made, const uint32_t* code, size_t words, const Site* sites, size_t count, size_t firstSite, const Options& options) {
    const uint32_t at = placeOf(key);
    // One that is known but was of no use stays: the program changes its code each time.
    if (at == NONE || words > 0xFFFF || made.marks.size() > 0xFFFF || made.fixes.size() > 0xFFFF || (!known.empty() && slot(at).record)) return;
    Record record = {0, 0, uint32_t(length), uint32_t(words), uint16_t(made.marks.size()), uint16_t(made.fixes.size()), uint16_t(count), uint16_t(made.sources.size())};
    Kept next = {at, std::vector<uint64_t>(sizeOf(record) / 8)};
    auto* const to = reinterpret_cast<Record*>(next.bytes.data());
    *to = record;
    memcpy(const_cast<Mark*>(marksOf(*to)), made.marks.data(), made.marks.size() * sizeof(Mark));
    for (size_t n = 0; n < made.fixes.size(); n++) {
        const Fix& fix = made.fixes[n];
        const uint64_t from = fix.kind == Fix::Program ? base : fix.kind == Fix::Ours ? Translator::anchor() : fix.kind == Fix::Number ? firstSite : 0;
        const int64_t value = int64_t(fix.value - from);
        if (value != value << 24 >> 24) return;
        const_cast<uint64_t*>(fixesOf(*to))[n] = pack(fix.word, fix.kind, value);
    }
    for (size_t n = 0; n < count; n++) {
        const int64_t target = int64_t(sites[n].target - base);
        if (target != int32_t(target)) return;
        const_cast<KeptSite*>(sitesOf(*to))[n] = {uint16_t(sites[n].at - code), uint16_t(sites[n].branch ? sites[n].branch - code : 0), int32_t(target)};
    }
    for (size_t n = 0; n < made.sources.size(); n++) {
        const uint64_t from = made.sources[n].from - base;
        if (from >= size || made.sources[n].size > size - from) return;
        const_cast<KeptSource*>(sourcesOf(*to))[n] = {uint32_t(from), made.sources[n].size};
    }
    memcpy(const_cast<uint32_t*>(wordsOf(*to)), code, words * 4);
    bool all;
    to->code = programHash(sourcesOf(*to), to->sources, base, options, all);
    if (!all) return;
    to->check = checkOf(*to);
    pendingBytes += next.bytes.size() * 8;
    pending.push_back(std::move(next));
}

std::vector<Kept> Book::take() {
    pendingBytes = 0;
    std::vector<Kept> all;
    all.swap(pending);
    return all;
}

void Book::giveBack(std::vector<Kept> back) {
    for (Kept& p : back) {
        pendingBytes += p.bytes.size() * 8;
        pending.push_back(std::move(p));
    }
}

std::vector<uint64_t> Book::batch(const std::vector<Kept>& pending, const std::vector<uint32_t>& known) {
    std::vector<uint32_t> skipped = known;
    // Told how to compare, this is written out here. The ready-made one lies in a library that is not there.
    std::sort(skipped.begin(), skipped.end(), [](uint32_t a, uint32_t b) { return a < b; });
    std::vector<const Kept*> chosen;
    size_t words = 0;
    for (const Kept& p : pending) {
        if (std::binary_search(skipped.begin(), skipped.end(), p.at)) continue;
        chosen.push_back(&p);
        words += p.bytes.size();
    }
    if (chosen.empty()) return {};
    const size_t head = (sizeof(Batch) + chosen.size() * sizeof(Place)) / 8;
    std::vector<uint64_t> result(head + words);
    auto* const batch = reinterpret_cast<Batch*>(result.data());
    auto* const places = reinterpret_cast<Place*>(batch + 1);
    size_t at = head;
    for (size_t n = 0; n < chosen.size(); n++) {
        places[n] = {chosen[n]->at, uint32_t(at * 8)};
        memcpy(&result[at], chosen[n]->bytes.data(), chosen[n]->bytes.size() * 8);
        at += chosen[n]->bytes.size();
    }
    *batch = {MAGIC, uint32_t(result.size() * 8), uint32_t(chosen.size()), 0};
    batch->check = mix(uint64_t(batch->bytes) << 32 | batch->count, places, chosen.size() * sizeof(Place));
    return result;
}

}  // namespace cpu
