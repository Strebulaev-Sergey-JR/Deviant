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
constexpr uint64_t NOT_OURS = 1ull << 63;   // on the start of a module whose own ARM code it was
constexpr size_t MOST_PLACES = 10;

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

// Finds the thread that took the most time since the last call.
void Watch::choose(uint64_t now) {
    std::map<uint64_t, uint64_t> next;
    HANDLE best = nullptr, last = nullptr;
    uint64_t most = 0;
    for (HANDLE one = nullptr; !NtGetNextThread(nt::PROCESS, last, THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, 0, 0, &one); last = one) {
        if (last && last != best) NtClose(last);
        Thread what = {};
        Took took = {};
        if (NtQueryInformationThread(one, WHAT_IT_IS, &what, sizeof(what), nullptr) || what.id == system::self()) continue;
        if (NtQueryInformationThread(one, TIME_IT_TOOK, &took, sizeof(took), nullptr)) continue;
        const uint64_t all = uint64_t(took.inSystem.QuadPart + took.outside.QuadPart);
        next[what.id] = all;
        const auto before = times.find(what.id);
        const uint64_t more = before == times.end() || before->second > all ? 0 : all - before->second;
        if (more <= most) continue;
        if (best) NtClose(best);
        best = one;
        most = more;
    }
    if (last && last != best) NtClose(last);
    // The first time there is nothing to compare with.
    share = !chosen ? 100 : uint32_t(most / (100 * (now - chosen)));
    if (thread) NtClose(thread);
    thread = best;
    times.swap(next);
    chosen = now;
}

void Watch::lookOnce() {
    alignas(16) CONTEXT context;
    context.ContextFlags = CONTEXT_CONTROL;
    // Nothing of ours is needed until the thread goes on, for it may have our locks.
    if (NtSuspendThread(thread, nullptr)) return;
    const NTSTATUS failed = NtGetContextThread(thread, &context);
    NtResumeThread(thread, nullptr);
    if (failed) return;
#ifdef __arm64ec__
    const uint64_t at = context.Rip;
#else
    const uint64_t at = context.Pc;
#endif
    looks++;
    Machine::Sight sight;
    if (!machine().look(reinterpret_cast<const void*>(at), sight)) {
        places[moduleOf(at) | NOT_OURS]++;
        return;
    }
    inCode++;
    whole += sight.whole;
    loose += sight.loose;
    orders += sight.orders;
    places[sight.pc & ~(PLACE - 1)]++;
}

void Watch::tell() {
    const Counts counts = machine().counts();
    const auto ofAll = [this](uint32_t part) { return uint64_t((part * 100 + looks / 2) / looks); };
    {
        constexpr const char* LOADS[] = {"acquiring", "newer", "fenced"};
        constexpr const char* STORES[] = {"releasing", "fenced", "barred"};
        Line line;
        line << "translator: " << counts.blocks << " pieces, " << counts.ahead << " of them ahead, " << counts.loose << " that compare themselves, "
            << counts.wholes << " parts as a whole and " << counts.closed << " of them over; ";
        if (facts.strict) line << LOADS[int(facts.loads)] << " loads and " << STORES[int(facts.stores)] << " stores, ";
        line << uint64_t(__atomic_load_n(&facts.lists, __ATOMIC_RELAXED)) << " modules tell which of them matter";
    }
    Line() << "the busiest thread took " << uint64_t(share) << "% of a core; of " << uint64_t(looks) << " looks at it " << ofAll(inCode)
        << "% were in the program's code: " << ofAll(whole) << "% as a whole, " << ofAll(loose) << "% where it compares itself, "
        << ofAll(orders) << "% at what keeps the order of memory";
    std::vector<std::pair<uint32_t, uint64_t>> most;
    for (const auto& [place, count] : places) most.push_back({count, place});
    std::sort(most.begin(), most.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    if (most.size() > MOST_PLACES) most.resize(MOST_PLACES);
    Line line;
    line << "it was mostly at";
    for (const auto& [count, place] : most) {
        line << (count == most.front().first && place == most.front().second ? " " : ", ");
        const uint64_t module = place & NOT_OURS ? place & ~NOT_OURS : moduleOf(place);
        if (place & NOT_OURS && !module) {
            line << "the system";
        } else if (place & NOT_OURS) {
            name(line, module);
            line << " itself";
        } else if (module) {
            name(line, module);
            line << "+";
            line.hex(place - module);
        } else {
            line << "code made at run time ";
            line.hex(place);
        }
        line << " " << ofAll(count) << "%";
    }
}

bool Watch::look() {
    if (told == TIMES) return false;
    const uint64_t now = system::ticks() / 1000000;
    if (!begun) begun = now;
    if (!chosen || now - chosen >= each) choose(now);
    if (share < busy) return false;
    if (now - begun < starts[told] * 1000ull || !thread) return true;
    lookOnce();
    if (looks < enough) return true;
    tell();
    looks = inCode = whole = loose = orders = 0;
    places.clear();
    told++;
    return true;
}

}  // namespace cpu
