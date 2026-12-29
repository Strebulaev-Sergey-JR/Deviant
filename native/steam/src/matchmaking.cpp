// Lobbies: where players of a game meet. The app holds what Steam says of them and asks Steam for
// what a game wants; here is what a game reads at once.
#include "calls.h"

#include <map>
#include <unordered_map>

namespace {

// What Steam takes for the same name.
struct Caseless {
    bool operator()(const std::string& a, const std::string& b) const { return _stricmp(a.c_str(), b.c_str()) < 0; }
};
using Data = std::map<std::string, std::string, Caseless>;

struct Member {
    u64 id;
    Data data;
};
struct Lobby {
    bool inside = false;
    u64 owner = 0;
    int limit = 0;
    int count = 0;
    Data data;
    std::vector<Member> members;
    std::map<int, std::pair<u64, std::vector<u8>>> said;
};

std::unordered_map<u64, Lobby> lobbies;
std::vector<u64> found;

// What has been asked to be left out of the next search.
struct Filter {
    int kind;
    std::string key;
    int value;
    std::string words;
    int comparison;
};
std::vector<Filter> filters;
int most = -1;

std::map<int, int> sockets;  // by the port they wait on
int lastSocket = 0;

// How many of its last words a lobby keeps for the game to read.
constexpr size_t MostSaid = 256;

// Steam's numbers for the kinds of conditions.
enum Kind { Words, Number, Slots, Near, Distance };

// What a library has done to a lobby, as in the app's Desk.
enum Do : u8 { Leave = 1, Refresh, SetData, DeleteData, SetMemberData, SetType, SetJoinable, SetLimit, SetOwner, Invite, Say };

const Lobby* lobby(u64 id) {
    const auto at = lobbies.find(id);
    return at == lobbies.end() ? nullptr : &at->second;
}

Data data(Reader& in) {
    Data made;
    for (u32 n = in.count(); n; n--) {
        std::string key = in.text();
        made[std::move(key)] = in.text();
    }
    return made;
}

const char* value(const Data& data, const char* key) {
    const auto at = data.find(key ? key : "");
    return at == data.end() ? "" : keep(at->second);
}

// Whether the app could do it. What it then knows has arrived here before its answer.
bool act(Do what, u64 id, const Writer& body = {}) {
    Writer question;
    question.put(u8(what)).put(id);
    question.bytes.insert(question.bytes.end(), body.bytes.begin(), body.bytes.end());
    std::vector<u8> answer;
    return askNow(LobbyDo, question, answer) && !answer.empty() && answer[0];
}

void add(Kind kind, const char* key, int value, const char* words = "", int comparison = 0) {
    Locked lock;
    filters.push_back({kind, key ? key : "", value, words ? words : "", comparison});
}

void tellSockets(bool open) { ask(Listening, Writer().put(u8(open))); }

}  // namespace

void takeLobby(Reader& in) {
    Lobby& one = lobbies[in.take<u64>()];
    one.inside = in.take<u8>();
    one.owner = in.take<u64>();
    one.limit = in.take<i32>();
    one.count = in.take<i32>();
    one.data = data(in);
    one.members.clear();
    for (u32 n = in.count(); n; n--) {
        const u64 id = in.take<u64>();
        meet(id, in.text());
        one.members.push_back({id, data(in)});
    }
}

void takeFound(Reader& in) {
    found.clear();
    for (u32 n = in.count(); n; n--) found.push_back(in.take<u64>());
}

void takeSaid(Reader& in) {
    Lobby& one = lobbies[in.take<u64>()];
    const int number = in.take<i32>();
    const u64 user = in.take<u64>();
    one.said[number] = {user, in.blob()};
    while (one.said.size() > MostSaid) one.said.erase(one.said.begin());
}

u64 Matchmaking::RequestLobbyList() {
    Writer question;
    {
        Locked lock;
        question.put(i32(most)).put(u32(filters.size()));
        for (const Filter& one : filters) question.put(i32(one.kind)).text(one.key.c_str()).put(i32(one.value)).text(one.words.c_str()).put(i32(one.comparison));
        filters.clear();
        most = -1;
    }
    return ask(LobbyList, question);
}
void Matchmaking::AddRequestLobbyListFilter(const char* key, const char* value) { add(Words, key, 0, value); }
void Matchmaking::AddRequestLobbyListStringFilter(const char* key, const char* value, int comparison) { add(Words, key, 0, value, comparison); }
void Matchmaking::AddRequestLobbyListNumericalFilter(const char* key, int value, int comparison) { add(Number, key, value, "", comparison); }
void Matchmaking::AddRequestLobbyListNearValueFilter(const char* key, int value) { add(Near, key, value); }
void Matchmaking::AddRequestLobbyListSlotsAvailableFilter() { add(Slots, "", 1); }
void Matchmaking::AddRequestLobbyListFilterSlotsAvailable(int slots) { add(Slots, "", slots); }
void Matchmaking::AddRequestLobbyListDistanceFilter(int distance) { add(Distance, "", distance); }
void Matchmaking::AddRequestLobbyListResultCountFilter(int count) {
    Locked lock;
    most = count;
}
u64 Matchmaking::GetLobbyByIndex(int n) {
    Locked lock;
    return n >= 0 && size_t(n) < found.size() ? found[size_t(n)] : 0;
}

u64 Matchmaking::CreateLobby(int type, int limit) { return ask(LobbyCreate, Writer().put(i32(type)).put(i32(limit))); }
// Older games say no limit, which leaves Steam's largest, and the oldest only whether it is listed.
u64 Matchmaking::CreateLobby(int type) { return CreateLobby(type, 250); }
u64 Matchmaking::CreateLobby(u8 unlisted) { return CreateLobby(unlisted ? 0 : 2, 250); }
u64 Matchmaking::CreateLobby(u64, u8 unlisted) { return CreateLobby(unlisted); }
u64 Matchmaking::JoinLobby(u64 id) { return ask(LobbyJoin, Writer().put(id)); }
void Matchmaking::LeaveLobby(u64 id) { act(Leave, id); }
bool Matchmaking::InviteUserToLobby(u64 id, u64 user) { return act(Invite, id, Writer().put(user)); }
bool Matchmaking::RequestLobbyData(u64 id) { return act(Refresh, id); }

int Matchmaking::GetNumLobbyMembers(u64 id) {
    Locked lock;
    const Lobby* one = lobby(id);
    return one ? one->count : 0;
}
u64 Matchmaking::GetLobbyMemberByIndex(u64 id, int n) {
    Locked lock;
    const Lobby* one = lobby(id);
    return one && n >= 0 && size_t(n) < one->members.size() ? one->members[size_t(n)].id : 0;
}
const char* Matchmaking::GetLobbyData(u64 id, const char* key) {
    Locked lock;
    const Lobby* one = lobby(id);
    return one ? value(one->data, key) : "";
}
int Matchmaking::GetLobbyDataCount(u64 id) {
    Locked lock;
    const Lobby* one = lobby(id);
    return one ? int(one->data.size()) : 0;
}
bool Matchmaking::GetLobbyDataByIndex(u64 id, int n, char* key, int keyRoom, char* value, int valueRoom) {
    Locked lock;
    const Lobby* one = lobby(id);
    if (!one || n < 0 || size_t(n) >= one->data.size()) return false;
    const auto at = std::next(one->data.begin(), n);
    copy(at->first, key, keyRoom);
    copy(at->second, value, valueRoom);
    return true;
}
bool Matchmaking::SetLobbyData(u64 id, const char* key, const char* value) { return act(SetData, id, Writer().text(key).text(value)); }
bool Matchmaking::DeleteLobbyData(u64 id, const char* key) { return act(DeleteData, id, Writer().text(key)); }
const char* Matchmaking::GetLobbyMemberData(u64 id, u64 user, const char* key) {
    Locked lock;
    if (const Lobby* one = lobby(id))
        for (const Member& member : one->members)
            if (member.id == user) return value(member.data, key);
    return "";
}
bool Matchmaking::SetLobbyMemberData(u64 id, const char* key, const char* value) { return act(SetMemberData, id, Writer().text(key).text(value)); }

bool Matchmaking::SendLobbyChatMsg(u64 id, const void* words, int size) {
    return words && size > 0 && act(Say, id, Writer().blob(words, size_t(size)));
}
int Matchmaking::GetLobbyChatEntry(u64 id, int number, u64* user, void* into, int size, int* kind) {
    Locked lock;
    if (user) *user = 0;
    if (kind) *kind = 0;
    const Lobby* one = lobby(id);
    if (!one) return 0;
    const auto at = one->said.find(number);
    if (at == one->said.end()) return 0;
    if (user) *user = at->second.first;
    // Steam's number for something said.
    if (kind) *kind = 1;
    const int given = into ? std::max(0, std::min(size, int(at->second.second.size()))) : 0;
    if (given) memcpy(into, at->second.second.data(), size_t(given));
    return given;
}

bool Matchmaking::SetLobbyMemberLimit(u64 id, int limit) { return act(SetLimit, id, Writer().put(i32(limit))); }
int Matchmaking::GetLobbyMemberLimit(u64 id) {
    Locked lock;
    const Lobby* one = lobby(id);
    return one ? one->limit : 0;
}
bool Matchmaking::SetLobbyType(u64 id, int type) { return act(SetType, id, Writer().put(i32(type))); }
bool Matchmaking::SetLobbyJoinable(u64 id, u8 joinable) { return act(SetJoinable, id, Writer().put(joinable)); }
u64 Matchmaking::GetLobbyOwner(u64 id) {
    Locked lock;
    const Lobby* one = lobby(id);
    return one && one->inside ? one->owner : 0;
}
bool Matchmaking::SetLobbyOwner(u64 id, u64 user) { return act(SetOwner, id, Writer().put(user)); }

int NetworkingSockets::CreateListenSocketP2P(int port) {
    int made;
    {
        Locked lock;
        // One to a port, and 0 is no socket.
        if (sockets.count(port)) return 0;
        made = sockets[port] = ++lastSocket;
    }
    tellSockets(true);
    return made;
}
int NetworkingSockets::CreateListenSocketP2P(int port, int, const void*) { return CreateListenSocketP2P(port); }
bool NetworkingSockets::CloseListenSocket(int socket) {
    bool none;
    {
        Locked lock;
        auto at = sockets.begin();
        while (at != sockets.end() && at->second != socket) at++;
        if (at == sockets.end()) return false;
        sockets.erase(at);
        none = sockets.empty();
    }
    if (none) tellSockets(false);
    return true;
}
