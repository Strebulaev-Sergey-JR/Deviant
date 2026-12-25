// What the player has reached. The game changes it here; the app keeps every change on the phone
// before it goes to Steam, and only Steam's answer makes it stored.
#include "calls.h"

#include <cstdio>
#include <unordered_map>

namespace {

struct Number {
    std::string name;
    bool real;  // with a point
    u32 bits;
    bool changed = false;
};
struct Achievement {
    std::string name;
    bool got;
    u32 when;
    std::string title;
    std::string words;
    bool hidden;
    bool bounded;  // has a number that leads to it
    bool real;
    u32 least, most;
    bool changed = false;
};
struct Record {
    bool known = false;
    std::vector<Number> numbers;
    std::vector<Achievement> achievements;
};

Record own;
std::unordered_map<u64, Record> theirs;

struct Share {
    std::string name;
    float percent;
};
// The one most players have comes first.
std::vector<Share> shares;

struct Leaderboard {
    std::string name;
    int count, order, kind;
};
std::unordered_map<u64, Leaderboard> boards;

struct Entry {
    u64 user;
    i32 rank, score;
    u64 attached;
    std::vector<i32> details;
};
std::unordered_map<u64, std::vector<Entry>> entryLists;

template <class T>
T* named(std::vector<T>& all, const char* name) {
    if (!name) return nullptr;
    for (T& one : all)
        if (!_stricmp(one.name.c_str(), name)) return &one;
    return nullptr;
}

bool number(Record& record, const char* name, bool real, void* into) {
    const Number* found = named(record.numbers, name);
    if (!found || found->real != real || !into) return false;
    memcpy(into, &found->bits, sizeof found->bits);
    return true;
}

bool set(const char* name, bool real, u32 bits) {
    Locked lock;
    Number* found = named(own.numbers, name);
    if (!found || found->real != real) return false;
    if (found->bits != bits) {
        found->bits = bits;
        found->changed = true;
    }
    return true;
}

bool reach(const char* name, bool got) {
    Locked lock;
    Achievement* found = named(own.achievements, name);
    if (!found) return false;
    if (found->got != got) {
        found->got = got;
        found->when = got ? u32(Utils::GetServerRealTime()) : 0;
        found->changed = true;
    }
    return true;
}

bool achieved(Record& record, const char* name, bool* got, u32* when) {
    const Achievement* found = named(record.achievements, name);
    if (!found) return false;
    if (got) *got = found->got;
    if (when) *when = found->when;
    return true;
}

Record& of(u64 user) { return user == account.id ? own : theirs[user]; }

struct Received {
    u64 game;
    i32 result;
    u32 user[2];
};

Received received(u64 user, Result result) {
    Received said{game.id, result, {}};
    memcpy(said.user, &user, sizeof user);
    return said;
}

int most(size_t n, char* name, int size, float* share, bool* got) {
    if (n >= shares.size()) return -1;
    copy(shares[n].name, name, size);
    if (share) *share = shares[n].percent;
    if (got) {
        const Achievement* mine = named(own.achievements, shares[n].name.c_str());
        *got = mine && mine->got;
    }
    return int(n);
}

bool entry(u64 entries, int n, void* into, i32* details, int room, size_t size) {
    struct {
        u64 user;
        i32 rank, score, details;
        u64 attached;
    } given;
    Locked lock;
    const auto found = entryLists.find(entries);
    if (found == entryLists.end() || n < 0 || size_t(n) >= found->second.size() || !into) return false;
    const Entry& one = found->second[size_t(n)];
    given = {one.user, one.rank, one.score, i32(one.details.size()), one.attached};
    memcpy(into, &given, size);
    for (int k = 0; details && k < room && size_t(k) < one.details.size(); k++) details[k] = one.details[size_t(k)];
    return true;
}

}  // namespace

void takeStats(Reader& in) {
    const u64 user = in.take<u64>();
    Record& record = of(user);
    // What the game has changed and not yet handed over stays as the game has it.
    const Record before = std::move(record);
    record = {};
    record.known = in.take<u8>();
    for (u32 n = in.count(); n; n--) {
        std::string name = in.text();
        const bool real = in.take<u8>();
        record.numbers.push_back({std::move(name), real, in.take<u32>()});
    }
    for (u32 n = in.count(); n; n--) {
        Achievement one;
        one.name = in.text();
        one.got = in.take<u8>();
        one.when = in.take<u32>();
        one.title = in.text();
        one.words = in.text();
        one.hidden = in.take<u8>();
        one.bounded = in.take<u8>();
        one.real = in.take<u8>();
        one.least = in.take<u32>();
        one.most = in.take<u32>();
        record.achievements.push_back(std::move(one));
    }
    for (const Number& old : before.numbers)
        if (Number* now = old.changed ? named(record.numbers, old.name.c_str()) : nullptr) now->bits = old.bits, now->changed = true;
    for (const Achievement& old : before.achievements)
        if (Achievement* now = old.changed ? named(record.achievements, old.name.c_str()) : nullptr)
            now->got = old.got, now->when = old.when, now->changed = true;
}

void takeShares(Reader& in) {
    shares.clear();
    for (u32 n = in.count(); n; n--) {
        std::string name = in.text();
        shares.push_back({std::move(name), in.take<float>()});
    }
}

void takeBoard(Reader& in) {
    const u64 id = in.take<u64>();
    Leaderboard board;
    board.name = in.text();
    board.count = in.take<i32>();
    board.order = in.take<i32>();
    board.kind = in.take<i32>();
    boards[id] = std::move(board);
}

void takeEntries(Reader& in) {
    const u64 id = in.take<u64>();
    // A game that shows its table again and again asks anew each time; the last few are enough.
    if (entryLists.size() > 32) entryLists.clear();
    std::vector<Entry>& list = entryLists[id];
    list.clear();
    for (u32 n = in.count(); n; n--) {
        Entry one;
        one.user = in.take<u64>();
        one.rank = in.take<i32>();
        one.score = in.take<i32>();
        one.attached = in.take<u64>();
        for (u32 k = in.count(); k; k--) one.details.push_back(in.take<i32>());
        list.push_back(std::move(one));
    }
}

bool UserStats::RequestCurrentStats() {
    Received said;
    {
        Locked lock;
        if (!account.id) return false;
        said = received(account.id, own.known ? Ok : NoConnection);
    }
    tell(StatsReceived, said);
    return true;
}

bool UserStats::GetStatInt(const char* name, i32* into) {
    Locked lock;
    return number(own, name, false, into);
}
bool UserStats::GetStatFloat(const char* name, float* into) {
    Locked lock;
    return number(own, name, true, into);
}
bool UserStats::SetStatInt(const char* name, int value) { return set(name, false, u32(value)); }
bool UserStats::SetStatFloat(const char* name, float value) {
    u32 bits;
    memcpy(&bits, &value, sizeof bits);
    // Neither endless nor no number at all: Steam would throw the whole lot away.
    return (bits & 0x7f800000) != 0x7f800000 && set(name, true, bits);
}

bool UserStats::GetAchievement(const char* name, bool* got) {
    Locked lock;
    return achieved(own, name, got, nullptr);
}
bool UserStats::SetAchievement(const char* name) { return reach(name, true); }
bool UserStats::ClearAchievement(const char* name) { return reach(name, false); }
bool UserStats::GetAchievementAndUnlockTime(const char* name, bool* got, u32* when) {
    Locked lock;
    return achieved(own, name, got, when);
}

bool UserStats::StoreStats() {
    Writer changes;
    {
        Locked lock;
        if (!own.known) return false;
        u32 count = 0;
        for (const Number& one : own.numbers) count += one.changed;
        changes.put(count);
        for (Number& one : own.numbers) {
            if (one.changed) changes.text(one.name.c_str()).put(one.bits);
            one.changed = false;
        }
        count = 0;
        for (const Achievement& one : own.achievements) count += one.changed;
        changes.put(count);
        for (Achievement& one : own.achievements) {
            if (one.changed) changes.text(one.name.c_str()).put(u8(one.got)).put(one.when);
            one.changed = false;
        }
    }
    send(StatsToStore, changes);
    return true;
}

int UserStats::GetAchievementIcon(const char* name) {
    std::string wanted;
    {
        Locked lock;
        const Achievement* found = named(own.achievements, name);
        if (!found) return 0;
        wanted = (found->got ? "icon " : "grey ") + found->name;
    }
    return pictureFor(wanted);
}

const char* UserStats::GetAchievementDisplayAttribute(const char* name, const char* what) {
    Locked lock;
    const Achievement* found = named(own.achievements, name);
    if (!found || !what) return "";
    if (!strcmp(what, "name")) return keep(found->title);
    if (!strcmp(what, "desc")) return keep(found->words);
    if (!strcmp(what, "hidden")) return found->hidden ? "1" : "0";
    return "";
}

// Only shown on the way there, and nothing is stored: there is no overlay to show it in.
bool UserStats::IndicateAchievementProgress(const char* name, int now, int all) {
    struct {
        u64 game;
        bool group;
        char name[128];
        u32 now, all;
    } said{};
    {
        Locked lock;
        const Achievement* found = named(own.achievements, name);
        if (!found || found->got || now < 0 || now >= all) return false;
        said.game = game.id;
        copy(found->name, said.name, sizeof said.name);
        said.now = u32(now);
        said.all = u32(all);
    }
    tell(AchievementStored, said);
    return true;
}

int UserStats::GetNumAchievements() {
    Locked lock;
    return int(own.achievements.size());
}
const char* UserStats::GetAchievementName(int n) {
    Locked lock;
    return n >= 0 && size_t(n) < own.achievements.size() ? keep(own.achievements[size_t(n)].name) : "";
}

u64 UserStats::RequestUserStats(u64 user) {
    Received said;
    {
        Locked lock;
        if (user != account.id) return ask(StatsOf, Writer().put(user));
        said = received(user, own.known ? Ok : NoConnection);
    }
    return finished(StatsReceived, said);
}
bool UserStats::GetUserStatInt(u64 user, const char* name, i32* into) {
    Locked lock;
    return number(of(user), name, false, into);
}
bool UserStats::GetUserStatFloat(u64 user, const char* name, float* into) {
    Locked lock;
    return number(of(user), name, true, into);
}
bool UserStats::GetUserAchievement(u64 user, const char* name, bool* got) {
    Locked lock;
    return achieved(of(user), name, got, nullptr);
}
bool UserStats::GetUserAchievementAndUnlockTime(u64 user, const char* name, bool* got, u32* when) {
    Locked lock;
    return achieved(of(user), name, got, when);
}

// What everything begins with is only in Steam's list, which the app has: it answers with that.
bool UserStats::ResetAllStats(u8 achievementsToo) {
    {
        Locked lock;
        if (!own.known) return false;
        for (Number& one : own.numbers) one.changed = false;
        for (Achievement& one : own.achievements)
            if (achievementsToo) one.got = one.changed = false, one.when = 0;
    }
    send(StatsToReset, Writer().put(u8(achievementsToo != 0)));
    return true;
}

u64 UserStats::FindOrCreateLeaderboard(const char* name, int order, int kind) {
    return ask(FindBoard, Writer().text(name).put(u8(1)).put(i32(order)).put(i32(kind)));
}
u64 UserStats::FindLeaderboard(const char* name) { return ask(FindBoard, Writer().text(name).put(u8(0)).put(i32(0)).put(i32(0))); }

const char* UserStats::GetLeaderboardName(u64 board) {
    Locked lock;
    const auto found = boards.find(board);
    return found == boards.end() ? "" : keep(found->second.name);
}
int UserStats::GetLeaderboardEntryCount(u64 board) {
    Locked lock;
    const auto found = boards.find(board);
    return found == boards.end() ? 0 : found->second.count;
}
int UserStats::GetLeaderboardSortMethod(u64 board) {
    Locked lock;
    const auto found = boards.find(board);
    return found == boards.end() ? 0 : found->second.order;
}
int UserStats::GetLeaderboardDisplayType(u64 board) {
    Locked lock;
    const auto found = boards.find(board);
    return found == boards.end() ? 0 : found->second.kind;
}

u64 UserStats::DownloadLeaderboardEntries(u64 board, int which, int first, int last) {
    return ask(BoardEntries, Writer().put(board).put(i32(which)).put(i32(first)).put(i32(last)));
}
u64 UserStats::DownloadLeaderboardEntriesForUsers(u64 board, const u64* users, int count) {
    // As many as Steam takes at once.
    if (!users || count < 1 || count > 100) return 0;
    Writer body;
    body.put(board).put(u32(count));
    for (int n = 0; n < count; n++) body.put(users[n]);
    return ask(BoardEntriesOf, body);
}
bool UserStats::GetDownloadedLeaderboardEntry(u64 entries, int n, void* into, i32* details, int most) {
    return entry(entries, n, into, details, most, 32);
}
// Before anything could be attached to an entry.
bool UserStats::GetDownloadedLeaderboardEntryShort(u64 entries, int n, void* into, i32* details, int most) {
    return entry(entries, n, into, details, most, 20);
}

u64 UserStats::UploadLeaderboardScore(u64 board, int score, const i32* details, int count) {
    return UploadLeaderboardScore(board, 1, score, details, count);
}
u64 UserStats::UploadLeaderboardScore(u64 board, int method, int score, const i32* details, int count) {
    if (count < 0 || count > 64 || (count && !details)) return 0;
    Writer body;
    body.put(board).put(i32(method)).put(i32(score)).put(u32(count));
    for (int n = 0; n < count; n++) body.put(details[n]);
    return ask(UploadScore, body);
}

u64 UserStats::GetNumberOfCurrentPlayers() { return ask(PlayersNow, Writer()); }

u64 UserStats::RequestGlobalAchievementPercentages() { return ask(Percentages, Writer()); }
int UserStats::GetMostAchievedAchievementInfo(char* name, int size, float* share, bool* got) {
    Locked lock;
    return most(0, name, size, share, got);
}
int UserStats::GetNextMostAchievedAchievementInfo(int before, char* name, int size, float* share, bool* got) {
    Locked lock;
    return before < 0 ? -1 : most(size_t(before) + 1, name, size, share, got);
}
bool UserStats::GetAchievementAchievedPercent(const char* name, float* share) {
    Locked lock;
    const Share* found = named(shares, name);
    if (!found || !share) return false;
    *share = found->percent;
    return true;
}

static bool limits(const char* name, bool real, void* least, void* most) {
    Locked lock;
    const Achievement* found = named(own.achievements, name);
    if (!found || !found->bounded || found->real != real || !least || !most) return false;
    memcpy(least, &found->least, sizeof found->least);
    memcpy(most, &found->most, sizeof found->most);
    return true;
}
bool UserStats::GetAchievementProgressLimitsInt(const char* name, i32* least, i32* most) { return limits(name, false, least, most); }
bool UserStats::GetAchievementProgressLimitsFloat(const char* name, float* least, float* most) { return limits(name, true, least, most); }
