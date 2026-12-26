#include "watch.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "common.h"

namespace cpu {

namespace {

constexpr auto WHAT_IT_IS = static_cast<THREADINFOCLASS>(0), TIME_IT_TOOK = static_cast<THREADINFOCLASS>(1);
struct Thread { NTSTATUS exit; void* block; uint64_t process, id; uint64_t affinity; LONG priority[2]; };
struct Took { LARGE_INTEGER created, ended, inSystem, outside; };

constexpr uint64_t PLACE = 64;              // bytes of the program's code that count as one place
constexpr uint64_t NOT_OURS = 1ull << 63;   // on what was not translated, but ARM code from the start

// One line of the report. Windows takes no more than about a thousand letters at once.
class Line {
public:
    Line& operator<<(const char* words) {
        while (*words && length < sizeof(text) - 2) text[length++] = *words++;
        return *this;
    }
    Line& operator<<(uint64_t number) { return add(number, 10); }
    Line& hex(uint64_t number) { return add(number, 16); }
    // The last part of the name of a file.
    Line& operator<<(const UNICODE_STRING& path) {
        const size_t count = path.Length / sizeof(WCHAR);
        size_t from = count;
        while (from && path.Buffer[from - 1] != L'\\') from--;
        for (; from < count && length < sizeof(text) - 2; from++) text[length++] = path.Buffer[from] < 127 ? char(path.Buffer[from]) : '?';
        return *this;
    }
    ~Line() {
        text[length++] = '\n';
        text[length] = 0;
        __wine_dbg_output(text);
    }

private:
    char text[900] = "gamedeck: ";
    size_t length = 10;
    Line& add(uint64_t number, uint32_t base) {
        char digits[24];
        size_t at = sizeof(digits) - 1;
        digits[at] = 0;
        do digits[--at] = "0123456789abcdef"[number % base];
        while (number /= base);
        return *this << digits + at;
    }
};

// What a thread took so far, in ten millionths of a second.
uint64_t timeOf(HANDLE thread) {
    Took took = {};
    if (NtQueryInformationThread(thread, TIME_IT_TOOK, &took, sizeof(took), nullptr)) return 0;
    return uint64_t(took.inSystem.QuadPart + took.outside.QuadPart);
}

uint64_t moduleOf(uint64_t address) {
    MEMORY_BASIC_INFORMATION info;
    if (NtQueryVirtualMemory(nt::PROCESS, reinterpret_cast<void*>(address), 0, &info, sizeof(info), nullptr)) return 0;
    return info.State == MEM_COMMIT && info.Type == MEM_IMAGE ? uint64_t(info.AllocationBase) : 0;
}

void name(Line& line, uint64_t module) {
    constexpr int NAME_OF_FILE = 2;
    struct { UNICODE_STRING text; WCHAR room[512]; } file = {};
    if (NtQueryVirtualMemory(nt::PROCESS, reinterpret_cast<void*>(module), NAME_OF_FILE, &file, sizeof(file), nullptr)) line << "a module";
    else line << file.text;
}

}  // namespace

Watch::Watch() {
    // For the test, which does not run for minutes.
    if (!nt::isSet(L"GAMEDECK_TEST_WATCH", false)) return;
    for (uint32_t& start : starts) start = 0;
    enough = 20;
    busy = 0;
    each = 1000;
}

// Finds the threads that took the most time since the last call.
void Watch::choose(uint64_t now) {
    struct Found { HANDLE thread; uint64_t more; };
    std::vector<Found> found;
    std::map<uint64_t, uint64_t> next;
    for (HANDLE one = nullptr; !NtGetNextThread(nt::PROCESS, one, THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, 0, 0, &one);) {
        found.push_back({one, 0});
        Thread what = {};
        if (NtQueryInformationThread(one, WHAT_IT_IS, &what, sizeof(what), nullptr) || what.id == system::self()) continue;
        const uint64_t all = next[what.id] = timeOf(one);
        const auto before = times.find(what.id);
        if (before != times.end() && before->second < all) found.back().more = all - before->second;
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.more > b.more; });
    // The first time there is nothing to compare with.
    share = !chosen ? 100 : found.empty() ? 0 : uint32_t(found[0].more / (100 * (now - chosen)));
    for (size_t n = 0; n < MOST; n++) {
        if (ones[n].thread) NtClose(ones[n].thread);
        ones[n] = {};
        if (n < found.size() && found[n].more) ones[n].thread = std::exchange(found[n].thread, nullptr);
    }
    for (const Found& one : found) if (one.thread) NtClose(one.thread);
    times.swap(next);
    chosen = now;
}

void Watch::lookAt(One& one) {
    alignas(16) CONTEXT context;
    context.ContextFlags = CONTEXT_CONTROL;
    // Nothing of ours is needed until the thread goes on, for it may have our locks.
    if (NtSuspendThread(one.thread, nullptr)) return;
    const NTSTATUS failed = NtGetContextThread(one.thread, &context);
    NtResumeThread(one.thread, nullptr);
    if (failed) return;
#ifdef __arm64ec__
    const uint64_t at = context.Rip;
#else
    const uint64_t at = context.Pc;
#endif
    one.looks++;
    Machine::Sight sight;
    if (!machine().look(reinterpret_cast<const void*>(at), sight)) {
        one.modules[moduleOf(at) | NOT_OURS]++;
        one.places[(at & ~(PLACE - 1)) | NOT_OURS]++;
        return;
    }
    one.inCode++;
    one.whole += sight.whole;
    one.loose += sight.loose;
    one.orders += sight.orders;
    one.modules[moduleOf(sight.pc)]++;
    one.places[sight.pc & ~(PLACE - 1)]++;
}

// Names what the thread was found at most often, with how often that was.
void Watch::tellMost(const char* words, const One& one, const std::map<uint64_t, uint32_t>& counts, size_t limit, bool places) {
    std::vector<std::pair<uint32_t, uint64_t>> most;
    for (const auto& [what, count] : counts) most.push_back({count, what});
    std::sort(most.begin(), most.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    if (most.size() > limit) most.resize(limit);
    Line line;
    line << words;
    for (size_t n = 0; n < most.size(); n++) {
        const uint64_t what = most[n].second & ~NOT_OURS, module = places ? moduleOf(what) : what;
        const bool notOurs = most[n].second & NOT_OURS;
        line << (n ? ", " : " ");
        if (module) name(line, module);
        else line << (notOurs ? "the system" : "code made at run time");
        if (places) (line << "+").hex(what - module);
        if (module && notOurs) line << " itself";
        line << " " << one.ofAll(most[n].first) << "%";
    }
}

void Watch::tell(uint64_t now) {
    const Counts counts = machine().counts();
    {
        constexpr const char* LOADS[] = {"acquiring", "newer", "fenced"};
        constexpr const char* STORES[] = {"releasing", "fenced", "barred"};
        Line line;
        line << "translator: " << counts.blocks << " pieces, " << counts.ahead << " of them ahead, " << counts.loose << " that compare themselves, "
            << counts.wholes << " parts as a whole and " << counts.closed << " of them over; ";
        if (facts.strict) line << LOADS[int(facts.loads)] << " loads and " << STORES[int(facts.stores)] << " stores, ";
        line << uint64_t(__atomic_load_n(&facts.lists, __ATOMIC_RELAXED)) << " modules tell which of them matter";
    }
    if (facts.strict) {
        Line line;
        line << "order of memory, in % of the usual way for reading, both, writing, far away:";
        for (int way = 0; way < OrderCosts::WAYS; way++) {
            line << (way ? ", " : " ") << OrderCosts::NAMES[way];
            for (int kind = 0; kind < OrderCosts::KINDS; kind++) line << (kind ? "/" : " ") << uint64_t(facts.order.of[way][kind]);
        }
    }
    for (One& one : ones) {
        if (!one.looks) continue;
        const uint64_t all = timeOf(one.thread), took = all > one.before ? all - one.before : 0;
        // The rest of the time it waited, and was found in the system or in ntdll then.
        Line() << (&one == ones ? "the busiest thread took " : "the next one took ") << took / (100 * std::max<uint64_t>(now - round, 1)) << "% of a core; of " << uint64_t(one.looks)
            << " looks at it " << one.ofAll(one.inCode) << "% were in the program's code: " << one.ofAll(one.whole) << "% as a whole, "
            << one.ofAll(one.loose) << "% where it compares itself, " << one.ofAll(one.orders) << "% at what keeps the order of memory";
        tellMost("it was in", one, one.modules, 8, false);
        if (&one == ones) tellMost("it was mostly at", one, one.places, 6, true);
    }
}

bool Watch::look() {
    if (told == TIMES) return false;
    const uint64_t now = system::ticks() / 1000000;
    if (!begun) begun = now;
    if (!round && (!chosen || now - chosen >= each)) choose(now);
    if (share < busy) return false;
    if (!round) {
        if (now - begun < starts[told] * 1000ull || !ones[0].thread) return true;
        // They stay the same until this round is over.
        for (One& one : ones) if (one.thread) one.before = timeOf(one.thread);
        round = now;
        turn = 0;
    }
    One& next = ones[turn++ % MOST];
    lookAt(next.thread ? next : ones[0]);
    if (turn < enough) return true;
    tell(now);
    for (One& one : ones) one = {.thread = one.thread};
    round = 0;
    told++;
    return true;
}

}  // namespace cpu
