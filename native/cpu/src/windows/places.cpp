#include "places.h"

#include <algorithm>
#include <cstring>
#include <iterator>

#include "../rows.h"
#include "common.h"

namespace cpu {

namespace {

// A place is the distance from the start of the module, with the top of the x87 stack above it, and the
// highest bit for one that the program may come to again and again.
constexpr uint32_t COUNTED = 1u << 31, DISTANCE = (1u << 28) - 1;
constexpr uint32_t KIND = 0x31444D47;  // what each file starts with: it is of this form
constexpr size_t MOST = 1 << 18;       // places of one module

// There is no library to sort plain numbers, only what is written out for an order of our own.
constexpr auto ASCENDING = [](uint32_t a, uint32_t b) { return a < b; };

// The name of a file for that module, or without one of the folder.
constexpr WCHAR FOLDER[] = L"\\??\\C:\\windows\\gamedeck";
struct Name {
    WCHAR text[64] = {};
    explicit Name(uint64_t identity = 0) {
        std::copy(std::begin(FOLDER), std::end(FOLDER), text);
        if (!identity) return;
        size_t at = std::size(FOLDER) - 1;
        text[at++] = L'\\';
        for (int shift = 60; shift >= 0; shift -= 4) text[at++] = WCHAR("0123456789abcdef"[identity >> shift & 15]);
        text[at] = 0;
    }
};

}  // namespace

Places::Known& Places::of(uint64_t identity) {
    const auto [at, isNew] = known.try_emplace(identity);
    Known& one = at->second;
    if (!isNew) return one;
    const Fixed<uint32_t> file(MOST + 1);
    const size_t bytes = nt::readFile(Name(identity).text, file.get(), (MOST + 1) * 4);
    if (bytes < 4 || file[0] != KIND) return one;
    one.sorted.assign(file.get() + 1, file.get() + bytes / 4);
    std::sort(one.sorted.begin(), one.sorted.end(), ASCENDING);
    one.sorted.erase(std::unique(one.sorted.begin(), one.sorted.end()), one.sorted.end());
    for (size_t n = 1; n < bytes / 4; n++) {
        // Some were found to be of the other kind only later.
        if (file[n] & COUNTED || !std::binary_search(one.sorted.begin(), one.sorted.end(), file[n] | COUNTED)) one.inOrder.push_back(file[n]);
    }
    return one;
}

size_t Places::likely(Ran* places, size_t most) {
    while (next == now.size()) {
        Modules::Found module;
        if (!modules().next(module)) {
            now = {};
            next = 0;
            return 0;
        }
        Known& one = of(module.identity);
        // One that was there before and came again starts over in whatever order.
        now = one.inOrder.empty() ? one.sorted : std::move(one.inOrder);
        one.inOrder = {};
        next = 0;
        base = module.base;
        size = module.size;
    }
    size_t count = 0;
    for (; next < now.size() && count < most; next++) {
        const uint32_t place = now[next];
        if ((place & DISTANCE) < size) places[count++] = {base + (place & DISTANCE), uint8_t(place >> 28 & 7), (place & COUNTED) != 0};
    }
    return count ? count : likely(places, most);
}

void Places::ran(const Ran* places, size_t count) {
    Modules::Found module = {};
    Known* one = nullptr;
    for (size_t n = 0; n < count; n++) {
        const Ran& place = places[n];
        if (!one || place.pc - module.base >= module.size) {
            one = modules().at(place.pc, module) ? &of(module.identity) : nullptr;
            if (!one) continue;
        }
        const uint64_t distance = place.pc - module.base;
        if (distance > DISTANCE || one->sorted.size() + one->added.size() >= MOST) continue;
        const uint32_t found = uint32_t(distance) | uint32_t(place.top) << 28, counted = found | COUNTED;
        const auto knows = [&](uint32_t what) { return std::binary_search(one->sorted.begin(), one->sorted.end(), what); };
        if (!knows(counted) && (place.counted || !knows(found))) one->added.push_back(place.counted ? counted : found);
    }
    nt::makeFolder(Name().text);
    for (auto& [identity, kept] : known) {
        if (kept.added.empty()) continue;
        nt::addToFile(Name(identity).text, KIND, kept.added.data(), kept.added.size() * 4);
        // There may be a few new ones every other second, and all of them are many.
        const auto before = ptrdiff_t(kept.sorted.size());
        std::sort(kept.added.begin(), kept.added.end(), ASCENDING);
        kept.sorted.insert(kept.sorted.end(), kept.added.begin(), kept.added.end());
        std::inplace_merge(kept.sorted.begin(), kept.sorted.begin() + before, kept.sorted.end(), ASCENDING);
        kept.added = {};
    }
}

}  // namespace cpu
