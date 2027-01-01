// The player's own name, friends and groups.
#include "calls.h"

#include <map>
#include <unordered_map>

namespace {

struct Person {
    std::string name;
    std::string nickname;
    int relation = 0;
    int state = 0;
    u64 playing = 0;
    bool known = false;
};
struct Clan {
    u64 id;
    std::string name;
    std::string tag;
};

// In the order Steam gave them, which a game counts through.
std::vector<u64> order;
std::unordered_map<u64, Person> people;
std::vector<Clan> clans;
std::map<std::string, std::string> presence;

constexpr int Friend = 3;

// Which of a game's kinds of friends somebody is, by Steam's number for how the two stand.
int kindOf(int relation) {
    switch (relation) {
        case 1: return 0x01;    // blocked
        case 2: return 0x80;    // asks to become one
        case 3: return 0x04;    // a friend
        case 4: return 0x02;    // was asked
        case 5: return 0x200;   // ignored
        case 6: return 0x400;   // a friend who is ignored
        default: return 0;
    }
}

const Person* person(u64 user) {
    const auto found = people.find(user);
    return found == people.end() ? nullptr : &found->second;
}

const Clan* clanOf(u64 id) {
    for (const Clan& clan : clans)
        if (clan.id == id) return &clan;
    return nullptr;
}

int picture(u64 user, char size) {
    return pictureFor(std::string("avatar ") + size + ' ' + std::to_string(user));
}

void sendPresence() {
    Writer all;
    {
        Locked lock;
        all.put(u32(presence.size()));
        for (const auto& [key, value] : presence) all.text(key.c_str()).text(value.c_str());
    }
    send(Presence, all);
}

}  // namespace

void takePeople(Reader& in) {
    order.clear();
    for (auto& [id, person] : people) person.relation = 0;
    for (u32 n = in.count(); n; n--) {
        const u64 id = in.take<u64>();
        Person& person = people[id];
        person.relation = in.take<i32>();
        person.state = in.take<i32>();
        person.playing = in.take<u64>();
        person.name = in.text();
        person.nickname = in.text();
        person.known = !person.name.empty();
        order.push_back(id);
    }
    clans.clear();
    for (u32 n = in.count(); n; n--) {
        const u64 id = in.take<u64>();
        std::string name = in.text();
        clans.push_back({id, std::move(name), in.text()});
    }
}

void takeOthers(Reader& in) {
    for (u32 n = in.count(); n; n--) {
        Person& person = people[in.take<u64>()];
        person.name = in.text();
        person.state = in.take<i32>();
        person.playing = in.take<u64>();
        person.known = true;
    }
}

const char* Friends::GetPersonaName() {
    Locked lock;
    return keep(account.name);
}
int Friends::GetPersonaState() {
    Locked lock;
    return account.online ? account.state : 0;
}

int Friends::GetFriendCount() { return GetFriendCount(0x04); }
int Friends::GetFriendCount(int kinds) {
    Locked lock;
    int count = 0;
    for (const u64 id : order) count += (kindOf(people[id].relation) & kinds) != 0;
    return count;
}
u64 Friends::GetFriendByIndex(int n) { return GetFriendByIndex(n, 0x04); }
u64 Friends::GetFriendByIndex(int n, int kinds) {
    Locked lock;
    for (const u64 id : order)
        if ((kindOf(people[id].relation) & kinds) && !n--) return id;
    return 0;
}

int Friends::GetFriendRelationship(u64 user) {
    Locked lock;
    const Person* found = person(user);
    return found ? found->relation : 0;
}
int Friends::GetFriendPersonaState(u64 user) {
    if (user == User::GetSteamID()) return GetPersonaState();
    Locked lock;
    const Person* found = person(user);
    return found ? found->state : 0;
}
const char* Friends::GetFriendPersonaName(u64 user) {
    if (user == User::GetSteamID()) return GetPersonaName();
    Locked lock;
    const Person* found = person(user);
    return found && found->known ? keep(found->name) : "[unknown]";
}

// Which game, and three more numbers about the server it is played on, which are left empty.
bool Friends::GetFriendGamePlayed(u64 user, void* into) {
    struct Playing {
        u64 game;
        u32 address;
        u16 port, queryPort;
        u64 lobby;
    };
    Locked lock;
    const Person* found = person(user);
    if (!found || !found->playing) return false;
    const Playing playing{found->playing, 0, 0, 0, 0};
    if (into) memcpy(into, &playing, sizeof playing);
    return true;
}

const char* Friends::GetFriendPersonaNameHistory(u64 user, int n) { return n ? "" : GetFriendPersonaName(user); }
const char* Friends::GetPlayerNickname(u64 user) {
    Locked lock;
    const Person* found = person(user);
    return found && !found->nickname.empty() ? keep(found->nickname) : nullptr;
}
bool Friends::HasFriend(u64 user) { return GetFriendRelationship(user) == Friend; }
bool Friends::HasFriend(u64 user, int kinds) { return kindOf(GetFriendRelationship(user)) & kinds; }

int Friends::GetClanCount() {
    Locked lock;
    return int(clans.size());
}
u64 Friends::GetClanByIndex(int n) {
    Locked lock;
    return n >= 0 && size_t(n) < clans.size() ? clans[size_t(n)].id : 0;
}
const char* Friends::GetClanName(u64 clan) {
    Locked lock;
    const Clan* found = clanOf(clan);
    return found ? keep(found->name) : "";
}
const char* Friends::GetClanTag(u64 clan) {
    Locked lock;
    const Clan* found = clanOf(clan);
    return found ? keep(found->tag) : "";
}

int Friends::GetSmallFriendAvatar(u64 user) { return picture(user, 's'); }
int Friends::GetMediumFriendAvatar(u64 user) { return picture(user, 'm'); }
int Friends::GetLargeFriendAvatar(u64 user) {
    const int number = picture(user, 'l');
    // For this one Steam says when it is still on its way.
    return number ? number : -1;
}

// Whether the game has to wait to hear of it.
bool Friends::RequestUserInformation(u64 user, u8) {
    if (user == User::GetSteamID()) return false;
    {
        Locked lock;
        const Person* found = person(user);
        if (found && found->known) return false;
    }
    send(WantedUser, Writer().put(user));
    return true;
}

bool Friends::SetRichPresence(const char* key, const char* value) {
    // What Steam allows: names of up to 64 letters, values of up to 256, and thirty of them.
    if (!key || !*key || strlen(key) >= 64 || (value && strlen(value) >= 256)) return false;
    {
        Locked lock;
        if (!value || !*value) {
            if (!presence.erase(key)) return true;
        } else {
            const auto found = presence.find(key);
            if (found != presence.end() && found->second == value) return true;
            if (found == presence.end() && presence.size() >= 30) return false;
            presence[key] = value;
        }
    }
    sendPresence();
    return true;
}
void Friends::ClearRichPresence() {
    {
        Locked lock;
        if (presence.empty()) return;
        presence.clear();
    }
    sendPresence();
}

const char* Friends::GetFriendRichPresence(u64 user, const char* key) {
    if (!key || user != User::GetSteamID()) return "";
    Locked lock;
    const auto found = presence.find(key);
    return found == presence.end() ? "" : keep(found->second);
}
int Friends::GetFriendRichPresenceKeyCount(u64 user) {
    if (user != User::GetSteamID()) return 0;
    Locked lock;
    return int(presence.size());
}
const char* Friends::GetFriendRichPresenceKeyByIndex(u64 user, int n) {
    if (user != User::GetSteamID()) return "";
    Locked lock;
    for (const auto& [key, value] : presence)
        if (!n--) return keep(key);
    return "";
}

// --- Steam's window over the game, which here is the app's own.

void Friends::ActivateGameOverlay(const char* dialog) { show(ShowOverlay, dialog ? dialog : ""); }
void Friends::ActivateGameOverlayToUser(const char*, u64 user) { show(ShowUser, std::to_string(user)); }
void Friends::ActivateGameOverlayToWebPage(const char* address) { show(ShowPage, address ? address : ""); }
void Friends::ActivateGameOverlayToWebPage(const char* address, int) { ActivateGameOverlayToWebPage(address); }
void Friends::ActivateGameOverlayToStore(u32 app) { show(ShowStore, std::to_string(app)); }
void Friends::ActivateGameOverlayToStore(u32 app, int) { show(ShowStore, std::to_string(app)); }
void Friends::ActivateGameOverlayInviteDialog(u64) { show(ShowOverlay, "friends"); }
void Friends::ActivateGameOverlayInviteDialogConnectString(const char*) { show(ShowOverlay, "friends"); }
