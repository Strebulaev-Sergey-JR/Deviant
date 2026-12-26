// How characters are taken apart and put together (string.Normalize, names on the internet). The
// class library does that itself and gets the tables for it from here, each cut down to the ranges
// that it names.
#include <map>

#include "icalls.h"

namespace clr {

namespace {

#include "unicode.inc"

enum Kind : u32 { COMPOSES, STAYS_APART, ONLY_ALIKE, COMPOSES_UNLESS_ALIKE };
// What is asked about a character, in the four forms.
enum : u8 { NO_NFD = 1, NO_NFKD = 2, NO_NFC = 4, MAYBE_NFC = 8, NO_NFKC = 16, MAYBE_NFKC = 32, NEVER_COMPOSED = 64 };

struct Ranges {
    struct Range { i32 start, end, count, first, last; };
    const Range* all;
    u64 count;
    explicit Ranges(const char* name) {
        Class* const cls = KNOWN("Mono.Globalization.Unicode", "NormalizationTableUtil");
        Object* thrown = nullptr;
        if (!tryStaticInit(cls, &thrown)) raise(thrown);
        Object* const indexer = *reinterpret_cast<Object**>(staticsOf(cls) + fieldOf(cls, name)->offset);
        auto* const ranges = get<Array*>(indexer, fieldOf(indexer->cls(), "ranges"));
        all = ranges->items<Range>();
        count = ranges->length;
    }
    i32 at(i32 what) const {
        for (u64 n = 0; n < count; n++) if (what >= all[n].start && what < all[n].end) return what - all[n].start + all[n].first;
        return -1;
    }
    size_t size() const { return count ? size_t(all[count - 1].last) : 0; }
};

void unicodeTables(void** properties, void** parts, void** partsOf, void** firstOf, void** composedOf, void** orders) {
    const Ranges flagged("Prop"), taken("Map"), ordered("Combining"), composed("Composite"), starting("Helper");
    auto* const flags = new u8[flagged.size()]();
    auto* const places = new i16[taken.size()]();
    auto* const order = new u8[ordered.size()]();
    auto* const whole = new u16[composed.size()]();
    auto* const first = new i16[starting.size()]();
    const auto flag = [&](u32 of, u32 what) { if (const i32 at = flagged.at(i32(of)); at >= 0) flags[at] |= u8(what); };

    struct Pair { u32 second, whole; };
    std::map<u32, std::vector<Pair>> pairs;
    std::vector<i32> others = {0};
    std::vector<std::pair<u32, size_t>> othersOf;
    for (size_t at = 0; at < std::size(PARTS); at += 2 + (PARTS[at + 1] & 0xFF)) {
        const u32 of = PARTS[at], kind = PARTS[at + 1] >> 8, count = PARTS[at + 1] & 0xFF;
        const u16* const into = PARTS + at + 2;
        flag(of, kind == ONLY_ALIKE ? NO_NFKD | NO_NFKC : NO_NFD | NO_NFKD);
        if (kind == STAYS_APART) flag(of, NO_NFC | NO_NFKC | NEVER_COMPOSED);
        if (kind == COMPOSES_UNLESS_ALIKE) flag(of, NO_NFKC);
        if (kind == COMPOSES || kind == COMPOSES_UNLESS_ALIKE) {
            pairs[into[0]].push_back({into[1], of});
            flag(into[1], MAYBE_NFC | MAYBE_NFKC);
            continue;
        }
        othersOf.push_back({of, others.size()});
        for (u32 n = 0; n < count; n++) {
            const bool two = into[n] >= 0xD800 && into[n] < 0xDC00 && n + 1 < count;
            others.push_back(two ? 0x10000 + ((into[n] - 0xD800) << 10) + (into[n + 1] - 0xDC00) : into[n]);
            n += two;
        }
        others.push_back(0);
    }
    for (u32 of = 0x1161; of <= 0x11C2; of++) if (of <= 0x1175 || of >= 0x11A8) flag(of, MAYBE_NFC | MAYBE_NFKC);  // Korean, put together by rule

    // Pairs with the same first character stand behind one another, where the library looks for what
    // they are together. Everything else follows after them.
    std::vector<i32> all(1);
    for (const auto& [start, list] : pairs) {
        size_t at = all.size();
        const auto fits = [&] {
            for (size_t n = 0; n < list.size(); n++) if (composed.at(i32(at + 3 * n)) < 0) return false;
            return true;
        };
        while (at < 0x8000 && !fits()) at++;
        if (at + 3 * list.size() >= 0x8000) continue;        // stays apart
        all.resize(at);
        if (const i32 to = starting.at(i32(start)); to >= 0) first[to] = i16(at);
        for (const Pair& pair : list) {
            whole[composed.at(i32(all.size()))] = u16(pair.whole);
            if (const i32 to = taken.at(i32(pair.whole)); to >= 0) places[to] = i16(all.size());
            all.insert(all.end(), {i32(start), i32(pair.second), 0});
        }
    }
    const size_t after = all.size();
    all.insert(all.end(), others.begin(), others.end());
    for (const auto& [of, at] : othersOf) if (const i32 to = taken.at(i32(of)); to >= 0 && after + at < 0x8000) places[to] = i16(after + at);
    for (size_t at = 0; at < std::size(ORDERS); at += 3)
        for (u32 of = ORDERS[at]; of <= ORDERS[at + 1]; of++) if (const i32 to = ordered.at(i32(of)); to >= 0) order[to] = u8(ORDERS[at + 2]);

    auto* const kept = new i32[all.size() + 1]();
    std::copy(all.begin(), all.end(), kept);
    *properties = flags;
    *parts = kept;
    *partsOf = places;
    *firstOf = first;
    *composedOf = whole;
    *orders = order;
}

const Internal unicode[] = {
    INTERNAL("System.Text.Normalization::load_normalization_resource", (void** a, void** b, void** c, void** d, void** e, void** f) -> void { unicodeTables(a, b, c, d, e, f); }),
};

} // namespace

void addUnicodeInternals() { addInternals(unicode, std::size(unicode)); }

} // namespace clr
