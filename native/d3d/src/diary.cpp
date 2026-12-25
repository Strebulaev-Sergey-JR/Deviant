#include "diary.h"

#include "dxbc.h"

#include <cstring>

namespace gd {
namespace {

// A file is this, a checksum of the rest, and entries: how many runs ago, how long, and what.
constexpr char MARK[] = "gdlist01";
constexpr size_t FRONT = 16;

}  // namespace

std::shared_ptr<Diary> Diary::open() {
    static Mutex lock;
    static std::weak_ptr<Diary> known;
    Guard guard(lock);
    auto diary = known.lock();
    if (!diary) known = diary = std::make_shared<Diary>(keptPath(".list"));
    return diary;
}

Diary::Diary(std::string path) : path_(std::move(path)) { read(); }

void Diary::read() {
    auto data = readWhole(path_);
    if (data.size() < FRONT || memcmp(data.data(), MARK, 8)) return;
    uint64_t sum = hashBytes(data.data() + FRONT, data.size() - FRONT).lo;
    if (memcmp(data.data() + 8, &sum, 8)) return;
    for (size_t at = FRONT; at + 3 <= data.size();) {
        uint16_t size;
        memcpy(&size, &data[at + 1], 2);
        if (at + 3 + size > data.size()) break;
        entries_.try_emplace(std::string(&data[at + 3], size), Entry{uint8_t(data[at])});
        at += 3 + size;
    }
}

std::vector<std::string> Diary::all(Kind kind, std::string_view front) {
    std::string name(1, kind);
    name += front;
    std::vector<std::string> out;
    Guard guard(lock_);
    for (auto at = entries_.lower_bound(name); at != entries_.end() && at->first.starts_with(name); ++at) out.push_back(at->first.substr(name.size()));
    return out;
}

void Diary::note(Kind kind, std::string_view what) {
    if (path_.empty() || what.size() >= 0xFFFF) return;
    std::string name(1, kind);
    name += what;
    Guard guard(lock_);
    auto [at, isNew] = entries_.try_emplace(std::move(name));
    if (at->second.today) return;
    // One that was not asked for in a while is written again too, or it would be forgotten.
    fresh_ |= isNew || at->second.runs > RUNS / 2;
    at->second.today = true;
}

void Diary::save() {
    Guard saving(saving_);
    std::vector<char> data(FRONT);
    {
        Guard guard(lock_);
        if (!fresh_) return;
        fresh_ = false;
        // The libraries for 9 and for 11 each have one of these, and some programs use both.
        read();
        size_t count = 0;
        for (auto& [what, entry] : entries_) {
            uint8_t runs = entry.today ? 0 : uint8_t(entry.runs + 1);
            if (runs > RUNS || ++count > MOST) continue;
            uint16_t size = uint16_t(what.size());
            data.push_back(char(runs));
            data.insert(data.end(), reinterpret_cast<char*>(&size), reinterpret_cast<char*>(&size) + 2);
            data.insert(data.end(), what.begin(), what.end());
        }
    }
    uint64_t sum = hashBytes(data.data() + FRONT, data.size() - FRONT).lo;
    memcpy(data.data(), MARK, 8);
    memcpy(data.data() + 8, &sum, 8);
    writeWhole(path_, data);
}

}  // namespace gd
