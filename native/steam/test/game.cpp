// A small game for the tests: it loads Valve's own library, untouched, as a real one does, and
// checks that it is told what tests/steam/Stand.kt answers in the place of the app.
//
//   game.exe steam_api.dll RELEASE result.txt
//
// where RELEASE says which one of Steamworks the library is from: 138, 151 or 165.
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "records.h"

#ifdef __i386__
#define THISCALL __attribute__((thiscall))
#else
#define THISCALL
#endif

using u64 = uint64_t;

static HMODULE library;
static FILE* out;
static int failures, checks;

static void check(bool right, const char* what, ...) {
    va_list list;
    va_start(list, what);
    checks++;
    if (!right) {
        failures++;
        fputs("wrong: ", out);
        vfprintf(out, what, list);
        fputc('\n', out);
    }
    va_end(list);
}

static bool there(const char* name) { return GetProcAddress(library, name); }

template <class R, class... A>
static R call(const char* name, A... arguments) {
    using Function = R(__cdecl*)(A...);
    const auto function = reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(library, name)));
    if (!function) {
        check(false, "the library has no %s", name);
        return R();
    }
    return function(arguments...);
}

// Yes and no come back in one byte, with anything in the rest.
template <class... A>
static bool yes(const char* name, A... arguments) { return call<unsigned char>(name, arguments...) != 0; }

// What a game hands to the library to be called with a record: an object as Microsoft's compiler
// makes it, with three functions.
struct Listener {
    const void* const* table;
    unsigned char flags = 0;
    int id;
    int size;
    int heard = 0;
    bool failed = false;
    std::vector<std::vector<char>> records;

    Listener(int id, int size);
    template <class T>
    const T* last() const { return records.empty() ? nullptr : reinterpret_cast<const T*>(records.back().data()); }
};
static void take(Listener* self, void* record) {
    self->heard++;
    self->records.emplace_back(static_cast<char*>(record), static_cast<char*>(record) + self->size);
}
static void THISCALL runResult(Listener* self, void* record, bool failed, u64) {
    self->failed = failed;
    take(self, record);
}
static void THISCALL run(Listener* self, void* record) { take(self, record); }
static int THISCALL sizeOf(Listener* self) { return self->size; }
static const void* const functions[] = {reinterpret_cast<const void*>(&runResult), reinterpret_cast<const void*>(&run), reinterpret_cast<const void*>(&sizeOf)};
Listener::Listener(int id, int size) : table(functions), id(id), size(size) {}

template <class Done>
static bool wait(Done done, int seconds = 20) {
    for (int n = 0; n < seconds * 50; n++) {
        call<void>("SteamAPI_RunCallbacks");
        if (done()) return true;
        Sleep(20);
    }
    return false;
}

static void* utils;

// Asks for a result the way games do that do not want to be called.
template <class T>
static bool result(u64 handle, int id, T& into, const char* what) {
    bool failed = false;
    check(handle, "%s was not even begun", what);
    if (!handle) return false;
    const bool done = wait([&] { return yes("SteamAPI_ISteamUtils_IsAPICallCompleted", utils, handle, &failed); });
    check(done && !failed, "%s: %s", what, done ? "failed" : "never ended");
    const bool given = done && yes("SteamAPI_ISteamUtils_GetAPICallResult", utils, handle, static_cast<void*>(&into), int(sizeof into), id, &failed);
    check(given, "%s has no result", what);
    return given && !failed;
}

static std::string text(const char* found) { return found ? found : "(nothing)"; }
static void same(const char* found, const char* wanted, const char* what) {
    check(text(found) == wanted, "%s is \"%s\", not \"%s\"", what, text(found).c_str(), wanted);
}

constexpr u64 Me = 76561197972611406ull, Friend = 76561197960287930ull;
constexpr unsigned App = 12340;

struct Release {
    int number;
    const char *client, *user, *friends, *utils, *apps, *stats, *storage, *workshop;
};
static const Release releases[] = {
    {138, "SteamClient017", "SteamUser019", "SteamFriends015", "SteamUtils008", "STEAMAPPS_INTERFACE_VERSION008", "STEAMUSERSTATS_INTERFACE_VERSION011",
     "STEAMREMOTESTORAGE_INTERFACE_VERSION014", "STEAMUGC_INTERFACE_VERSION009"},
    {151, "SteamClient020", "SteamUser021", "SteamFriends017", "SteamUtils010", "STEAMAPPS_INTERFACE_VERSION008", "STEAMUSERSTATS_INTERFACE_VERSION012",
     "STEAMREMOTESTORAGE_INTERFACE_VERSION014", "STEAMUGC_INTERFACE_VERSION015"},
    {165, "SteamClient023", "SteamUser023", "SteamFriends018", "SteamUtils011", "STEAMAPPS_INTERFACE_VERSION009", "STEAMUSERSTATS_INTERFACE_VERSION013",
     "STEAMREMOTESTORAGE_INTERFACE_VERSION016", "STEAMUGC_INTERFACE_VERSION021"},
};

// What a game built with the newest headers says it was built against.
static const char Wanted[] =
    "SteamUtils011\0SteamNetworkingUtils004\0SteamUser023\0SteamFriends018\0SteamMatchMaking009\0SteamMatchMakingServers003\0"
    "STEAMUSERSTATS_INTERFACE_VERSION013\0STEAMAPPS_INTERFACE_VERSION009\0SteamNetworking006\0STEAMREMOTESTORAGE_INTERFACE_VERSION016\0"
    "STEAMSCREENSHOTS_INTERFACE_VERSION003\0STEAMHTTP_INTERFACE_VERSION003\0SteamController008\0STEAMUGC_INTERFACE_VERSION021\0"
    "STEAMMUSIC_INTERFACE_VERSION001\0STEAMHTMLSURFACE_INTERFACE_VERSION_005\0STEAMINVENTORY_INTERFACE_V003\0STEAMTIMELINE_INTERFACE_V004\0"
    "STEAMVIDEO_INTERFACE_V007\0STEAMPARENTALSETTINGS_INTERFACE_VERSION001\0SteamInput007\0STEAMREMOTEPLAY_INTERFACE_VERSION004\0"
    "SteamNetworkingMessages002\0SteamNetworkingSockets013\0";

static bool begin() {
    char why[1024] = "";
    if (there("SteamInternal_SteamAPI_Init")) {
        const int outcome = call<int>("SteamInternal_SteamAPI_Init", Wanted, why);
        check(!outcome, "it does not begin: %d %s", outcome, why);
        return !outcome;
    }
    const bool begun = yes("SteamAPI_Init");
    check(begun, "it does not begin");
    return begun;
}

static void account(void* user, void* friends) {
    const u64 id = call<u64>("SteamAPI_ISteamUser_GetSteamID", user);
    check(id == Me, "the player is %llu", id);
    check(yes("SteamAPI_ISteamUser_BLoggedOn", user), "nobody is logged on");
    same(call<const char*>("SteamAPI_ISteamFriends_GetPersonaName", friends), "Pl\xc3\xa4yer One", "the player's name");
    check(call<int>("SteamAPI_ISteamFriends_GetPersonaState", friends) == 1, "the player is not online");
    check(call<int>("SteamAPI_ISteamFriends_GetFriendCount", friends, 4) == 2, "the friends are not two");
    check(call<u64>("SteamAPI_ISteamFriends_GetFriendByIndex", friends, 0, 4) == Friend, "the first friend is somebody else");
    same(call<const char*>("SteamAPI_ISteamFriends_GetFriendPersonaName", friends, Friend), "Gabe", "the friend's name");
    check(call<int>("SteamAPI_ISteamFriends_GetFriendRelationship", friends, Friend) == 3, "the friend is none");
    check(call<int>("SteamAPI_ISteamFriends_GetClanCount", friends) == 1, "the groups are not one");
    char folder[300] = "";
    check(yes("SteamAPI_ISteamUser_GetUserDataFolder", user, folder, int(sizeof folder)) && folder[0], "there is no folder for the player");
    // Somebody the player does not know is asked for.
    Listener changed(304, sizeof(PersonaStateChange));
    call<void>("SteamAPI_RegisterCallback", static_cast<void*>(&changed), changed.id);
    const u64 other = Friend + 1000;
    check(yes("SteamAPI_ISteamFriends_RequestUserInformation", friends, other, true), "a stranger is known");
    check(wait([&] { return changed.heard; }) && changed.last<PersonaStateChange>()->user == other, "nothing was heard of the stranger");
    same(call<const char*>("SteamAPI_ISteamFriends_GetFriendPersonaName", friends, other), "Stranger", "the stranger's name");
    call<void>("SteamAPI_UnregisterCallback", static_cast<void*>(&changed));

    Listener loaded(334, sizeof(AvatarImageLoaded));
    call<void>("SteamAPI_RegisterCallback", static_cast<void*>(&loaded), loaded.id);
    check(call<int>("SteamAPI_ISteamFriends_GetLargeFriendAvatar", friends, Friend) == -1, "the picture is there before it was fetched");
    check(wait([&] { return loaded.heard; }), "no picture came");
    call<void>("SteamAPI_UnregisterCallback", static_cast<void*>(&loaded));
    const int picture = call<int>("SteamAPI_ISteamFriends_GetLargeFriendAvatar", friends, Friend);
    unsigned width = 0, height = 0;
    check(picture > 0 && yes("SteamAPI_ISteamUtils_GetImageSize", utils, picture, &width, &height) && width == 4 && height == 2, "the picture is %ux%u", width, height);
    unsigned char colours[32] = {};
    check(yes("SteamAPI_ISteamUtils_GetImageRGBA", utils, picture, colours, 32) && colours[0] == 0 && colours[31] == 31, "the picture's colours are wrong");
    check(yes("SteamAPI_ISteamFriends_SetRichPresence", friends, "status", "Testing"), "no status could be set");
}

static void game(void* apps) {
    check(call<unsigned>("SteamAPI_ISteamUtils_GetAppID", utils) == App, "it is another game");
    check(yes("SteamAPI_ISteamApps_BIsSubscribed", apps), "the game is not owned");
    check(yes("SteamAPI_ISteamApps_BIsSubscribedApp", apps, App) && yes("SteamAPI_ISteamApps_BIsSubscribedApp", apps, 400u), "an owned game is not");
    check(!yes("SteamAPI_ISteamApps_BIsSubscribedApp", apps, 401u), "a game is owned that is not");
    check(yes("SteamAPI_ISteamApps_BIsDlcInstalled", apps, 12341u), "the bought addition is missing");
    check(!yes("SteamAPI_ISteamApps_BIsDlcInstalled", apps, 12342u), "an addition is there that was not bought");
    check(call<int>("SteamAPI_ISteamApps_GetDLCCount", apps) == 2, "the additions are not two");
    unsigned addition = 0;
    bool available = false;
    char name[64] = "";
    check(yes("SteamAPI_ISteamApps_BGetDLCDataByIndex", apps, 1, &addition, &available, name, int(sizeof name)) && addition == 12342, "the second addition is %u", addition);
    same(name, "Second", "the second addition's name");
    same(call<const char*>("SteamAPI_ISteamApps_GetCurrentGameLanguage", apps), "english", "the language");
    char folder[300] = "";
    check(call<unsigned>("SteamAPI_ISteamApps_GetAppInstallDir", apps, App, folder, unsigned(sizeof folder)), "the game is nowhere");
    same(folder, "C:\\game", "the game's folder");
    check(call<int>("SteamAPI_ISteamApps_GetAppBuildId", apps) == 777, "it is another build");
    check(call<u64>("SteamAPI_ISteamApps_GetAppOwner", apps) == Me, "somebody else owns it");
    check(!yes("SteamAPI_ISteamUtils_IsOverlayEnabled", utils), "there is an overlay");
}

static void stats(void* stats, const Release& release) {
    const bool named = there("SteamAPI_ISteamUserStats_GetStatInt32");
    // In the oldest release both kinds of a call had one name, and the second a number after it.
    const char* getInt = named ? "SteamAPI_ISteamUserStats_GetStatInt32" : "SteamAPI_ISteamUserStats_GetStat";
    const char* getFloat = named ? "SteamAPI_ISteamUserStats_GetStatFloat" : "SteamAPI_ISteamUserStats_GetStat0";
    const char* setInt = named ? "SteamAPI_ISteamUserStats_SetStatInt32" : "SteamAPI_ISteamUserStats_SetStat";
    const char* setFloat = named ? "SteamAPI_ISteamUserStats_SetStatFloat" : "SteamAPI_ISteamUserStats_SetStat0";
    Listener received(1101, sizeof(UserStatsReceived)), stored(1102, sizeof(UserStatsStored)), unlocked(1103, sizeof(UserAchievementStored));
    for (Listener* one : {&received, &stored, &unlocked}) call<void>("SteamAPI_RegisterCallback", static_cast<void*>(one), one->id);
    if (release.number < 165) {
        check(yes("SteamAPI_ISteamUserStats_RequestCurrentStats", stats), "the stats cannot be asked for");
        check(wait([&] { return received.heard; }), "the stats never came");
        const auto* said = received.last<UserStatsReceived>();
        u64 user = 0;
        if (said) memcpy(&user, said->user, sizeof user);
        check(said && said->game == App && said->result == 1 && user == Me, "the stats are of somebody else");
    }
    int whole = 0;
    float real = 0;
    check(yes(getInt, stats, "wins", &whole) && whole == 7, "the wins are %d", whole);
    check(yes(getFloat, stats, "distance", &real) && real == 1.5f, "the distance is %f", real);
    check(!yes(getInt, stats, "distance", &whole), "a number with a point was given as one without");
    check(!yes(getInt, stats, "nothing", &whole), "there is a number that is not");
    check(call<unsigned>("SteamAPI_ISteamUserStats_GetNumAchievements", stats) == 3, "the achievements are not three");
    same(call<const char*>("SteamAPI_ISteamUserStats_GetAchievementName", stats, 1u), "SECOND", "the second achievement");
    bool got = false;
    unsigned when = 0;
    check(yes("SteamAPI_ISteamUserStats_GetAchievementAndUnlockTime", stats, "FIRST", &got, &when) && got && when == 1500000000, "the first was reached at %u", when);
    check(yes("SteamAPI_ISteamUserStats_GetAchievement", stats, "SECOND", &got) && !got, "the second is reached already");
    same(call<const char*>("SteamAPI_ISteamUserStats_GetAchievementDisplayAttribute", stats, "SECOND", "name"), "The second", "its title");
    same(call<const char*>("SteamAPI_ISteamUserStats_GetAchievementDisplayAttribute", stats, "SECOND", "hidden"), "1", "whether it is hidden");

    check(yes(setInt, stats, "wins", 8) && yes(setFloat, stats, "distance", 2.25f) && yes("SteamAPI_ISteamUserStats_SetAchievement", stats, "SECOND"), "nothing can be set");
    check(yes(getInt, stats, "wins", &whole) && whole == 8, "the wins stay %d", whole);
    const int before = stored.heard;
    check(yes("SteamAPI_ISteamUserStats_StoreStats", stats), "the stats cannot be stored");
    check(wait([&] { return stored.heard > before && unlocked.heard; }), "Steam did not say that it stored them");
    check(stored.last<UserStatsStored>() && stored.last<UserStatsStored>()->result == 1, "Steam did not take them");
    check(unlocked.last<UserAchievementStored>() && !strcmp(unlocked.last<UserAchievementStored>()->name, "SECOND"), "another achievement was reached");
    // The third stands for ten wins.
    if (release.number >= 151) {
        int least = 0, most = 0;
        check(yes("SteamAPI_ISteamUserStats_GetAchievementProgressLimitsInt32", stats, "TENTH", &least, &most) && most == 10, "it takes %d wins", most);
    }
    for (Listener* one : {&received, &stored, &unlocked}) call<void>("SteamAPI_UnregisterCallback", static_cast<void*>(one));

    LeaderboardFindResult found{};
    if (result(call<u64>("SteamAPI_ISteamUserStats_FindLeaderboard", stats, "Fastest"), 1104, found, "looking for a leaderboard")) {
        check(found.found && found.board == 99, "it is leaderboard %llu", found.board);
        same(call<const char*>("SteamAPI_ISteamUserStats_GetLeaderboardName", stats, found.board), "Fastest", "the leaderboard's name");
        check(call<int>("SteamAPI_ISteamUserStats_GetLeaderboardEntryCount", stats, found.board) == 2, "its entries are not two");
        LeaderboardScoresDownloaded scores{};
        if (result(call<u64>("SteamAPI_ISteamUserStats_DownloadLeaderboardEntries", stats, found.board, 0, 1, 10), 1105, scores, "reading a leaderboard")) {
            check(scores.count == 2, "it has %d entries", scores.count);
            LeaderboardEntry entry{};
            int details[4] = {};
            check(yes("SteamAPI_ISteamUserStats_GetDownloadedLeaderboardEntry", stats, scores.entries, 1, &entry, details, 4), "the second entry is missing");
            u64 user;
            memcpy(&user, entry.user, sizeof user);
            check(user == Me && entry.rank == 2 && entry.score == 1234 && entry.details == 2 && details[1] == 22, "the second entry is wrong");
        }
        const int extra[] = {5, 6};
        LeaderboardScoreUploaded uploaded{};
        if (result(call<u64>("SteamAPI_ISteamUserStats_UploadLeaderboardScore", stats, found.board, 1, 1300, extra, 2), 1106, uploaded, "adding a score"))
            check(uploaded.success && uploaded.changed && uploaded.score == 1300 && uploaded.now == 1 && uploaded.before == 2, "the score was not added");
    }
    // This one by being called, as most games do.
    Listener players(1107, sizeof(NumberOfCurrentPlayers));
    const u64 asked = call<u64>("SteamAPI_ISteamUserStats_GetNumberOfCurrentPlayers", stats);
    call<void>("SteamAPI_RegisterCallResult", static_cast<void*>(&players), asked);
    check(wait([&] { return players.heard; }) && !players.failed && players.last<NumberOfCurrentPlayers>()->players == 4321, "the players were not counted");

    GlobalAchievementPercentagesReady shares{};
    float percent = 0;
    if (result(call<u64>("SteamAPI_ISteamUserStats_RequestGlobalAchievementPercentages", stats), 1110, shares, "asking for everybody's achievements"))
        check(yes("SteamAPI_ISteamUserStats_GetAchievementAchievedPercent", stats, "FIRST", &percent) && percent == 50.5f, "the first has been reached by %f", percent);
}

static void storage(void* storage) {
    check(yes("SteamAPI_ISteamRemoteStorage_IsCloudEnabledForAccount", storage) && yes("SteamAPI_ISteamRemoteStorage_IsCloudEnabledForApp", storage), "there is no cloud");
    char read[64] = "";
    check(call<int>("SteamAPI_ISteamRemoteStorage_GetFileSize", storage, "from-steam.txt") == 5, "the save from Steam is missing");
    check(call<int>("SteamAPI_ISteamRemoteStorage_FileRead", storage, "FROM-steam.txt", read, int(sizeof read)) == 5 && !strcmp(read, "hello"), "it says \"%s\"", read);
    check(yes("SteamAPI_ISteamRemoteStorage_FilePersisted", storage, "from-steam.txt"), "Steam has lost what came from it");
    check(yes("SteamAPI_ISteamRemoteStorage_FileWrite", storage, "slot/one.sav", "12345678", 8), "nothing can be saved");
    check(yes("SteamAPI_ISteamRemoteStorage_FileExists", storage, "slot/one.sav"), "the save is not there");
    check(!yes("SteamAPI_ISteamRemoteStorage_FilePersisted", storage, "slot/one.sav"), "Steam is said to have what it has not");
    check(!yes("SteamAPI_ISteamRemoteStorage_FileWrite", storage, "../outside.sav", "1", 1), "a save leaves its folder");
    const int count = call<int>("SteamAPI_ISteamRemoteStorage_GetFileCount", storage);
    bool listed = false;
    for (int n = 0; n < count; n++) {
        int size = 0;
        const std::string name = text(call<const char*>("SteamAPI_ISteamRemoteStorage_GetFileNameAndSize", storage, n, &size));
        listed |= name == "slot/one.sav" && size == 8;
    }
    check(count == 2 && listed, "the saves are not listed: %d", count);
    u64 all = 0, left = 0;
    check(yes("SteamAPI_ISteamRemoteStorage_GetQuota", storage, &all, &left) && all == 1000000 && left == 1000000 - 13, "there is room for %llu of %llu", left, all);
    RemoteStorageFileReadAsyncComplete done{};
    const u64 reading = call<u64>("SteamAPI_ISteamRemoteStorage_FileReadAsync", storage, "slot/one.sav", 2u, 4u);
    if (result(reading, 1332, done, "reading a save")) {
        memset(read, 0, sizeof read);
        check(done.count == 4 && yes("SteamAPI_ISteamRemoteStorage_FileReadAsyncComplete", storage, reading, read, 4u) && !strcmp(read, "3456"), "it reads \"%s\"", read);
    }
    const u64 stream = call<u64>("SteamAPI_ISteamRemoteStorage_FileWriteStreamOpen", storage, "two.sav");
    check(yes("SteamAPI_ISteamRemoteStorage_FileWriteStreamWriteChunk", storage, stream, "ab", 2) &&
          yes("SteamAPI_ISteamRemoteStorage_FileWriteStreamWriteChunk", storage, stream, "cd", 2) &&
          yes("SteamAPI_ISteamRemoteStorage_FileWriteStreamClose", storage, stream) &&
          call<int>("SteamAPI_ISteamRemoteStorage_GetFileSize", storage, "two.sav") == 4, "a save cannot be written in pieces");
    check(yes("SteamAPI_ISteamRemoteStorage_FileDelete", storage, "two.sav") && !yes("SteamAPI_ISteamRemoteStorage_FileExists", storage, "two.sav"), "a save cannot be deleted");
}

static void tickets(void* user, const Release& release) {
    Listener given(163, sizeof(GetAuthSessionTicketResponse));
    call<void>("SteamAPI_RegisterCallback", static_cast<void*>(&given), given.id);
    unsigned char ticket[1024] = {};
    unsigned size = 0;
    const char* name = "SteamAPI_ISteamUser_GetAuthSessionTicket";
    const unsigned number = release.number >= 157 ? call<unsigned>(name, user, static_cast<void*>(ticket), int(sizeof ticket), &size, static_cast<const void*>(nullptr))
                                                  : call<unsigned>(name, user, static_cast<void*>(ticket), int(sizeof ticket), &size);
    check(number && size == 234 && ticket[0] == 20 && ticket[233] == 233, "the ticket has %u bytes", size);
    check(wait([&] { return given.heard; }) && given.last<GetAuthSessionTicketResponse>()->ticket == number && given.last<GetAuthSessionTicketResponse>()->result == 1, "the ticket was not confirmed");
    call<void>("SteamAPI_UnregisterCallback", static_cast<void*>(&given));
    call<void>("SteamAPI_ISteamUser_CancelAuthTicket", user, number);
    if (release.number >= 157) {
        Listener web(168, sizeof(GetTicketForWebApiResponse));
        call<void>("SteamAPI_RegisterCallback", static_cast<void*>(&web), web.id);
        const unsigned forWeb = call<unsigned>("SteamAPI_ISteamUser_GetAuthTicketForWebApi", user, "service");
        check(wait([&] { return web.heard; }) && web.last<GetTicketForWebApiResponse>()->ticket == forWeb && web.last<GetTicketForWebApiResponse>()->size == 100, "no ticket for the web came");
        call<void>("SteamAPI_UnregisterCallback", static_cast<void*>(&web));
    }
    EncryptedAppTicketResponse sealed{};
    if (result(call<u64>("SteamAPI_ISteamUser_RequestEncryptedAppTicket", user, static_cast<void*>(ticket), 4), 154, sealed, "asking for a sealed ticket")) {
        unsigned char data[256];
        check(yes("SteamAPI_ISteamUser_GetEncryptedAppTicket", user, static_cast<void*>(data), int(sizeof data), &size) && size == 50 && data[49] == 49, "the sealed ticket has %u bytes", size);
    }
}

static void workshop(void* workshop, const Release& release) {
    const char* count = "SteamAPI_ISteamUGC_GetNumSubscribedItems";
    const unsigned items = release.number >= 163 ? call<unsigned>(count, workshop, false) : call<unsigned>(count, workshop);
    check(items == 1, "%u things are chosen in the workshop", items);
    u64 item = 0;
    if (release.number >= 163) call<unsigned>("SteamAPI_ISteamUGC_GetSubscribedItems", workshop, &item, 1u, false);
    else call<unsigned>("SteamAPI_ISteamUGC_GetSubscribedItems", workshop, &item, 1u);
    check(item == 5555 && call<unsigned>("SteamAPI_ISteamUGC_GetItemState", workshop, item) == 5, "it is another thing");
    u64 size = 0;
    char folder[300] = "";
    unsigned when = 0;
    check(yes("SteamAPI_ISteamUGC_GetItemInstallInfo", workshop, item, &size, folder, unsigned(sizeof folder), &when) && size == 42 && when == 1600000000, "it is not there");
    same(folder, "C:\\workshop\\5555", "its folder");
}

static void lobbies(void* lobbies, void* sockets) {
    constexpr u64 Mine = 109775240917770001ull, Theirs = 109775240917770002ull;
    const char* const get = "SteamAPI_ISteamMatchmaking_GetLobbyData";
    static Listener created(513, sizeof(LobbyCreated)), entered(504, sizeof(LobbyEnter)), changed(505, sizeof(LobbyDataUpdate)),
        said(507, sizeof(LobbyChatMsg)), listed(510, sizeof(LobbyMatchList));
    for (Listener* one : {&created, &entered, &changed, &said, &listed}) call<void>("SteamAPI_RegisterCallback", static_cast<void*>(one), one->id);

    LobbyCreated made{};
    if (!result(call<u64>("SteamAPI_ISteamMatchmaking_CreateLobby", lobbies, 2, 4), 513, made, "making a lobby")) return;
    check(made.result == 1 && made.lobby == Mine, "the lobby is another");
    check(wait([&] { return created.heard && entered.heard && changed.heard; }), "the new lobby is not told of");
    check(entered.last<LobbyEnter>() && entered.last<LobbyEnter>()->lobby == Mine && entered.last<LobbyEnter>()->response == 1, "it was not entered");
    check(call<int>("SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", lobbies, Mine) == 1, "there is not one in it");
    check(call<u64>("SteamAPI_ISteamMatchmaking_GetLobbyOwner", lobbies, Mine) == Me, "it is somebody else's");
    check(yes("SteamAPI_ISteamMatchmaking_SetLobbyData", lobbies, Mine, "name", "Mine"), "no data could be set");
    same(call<const char*>(get, lobbies, Mine, "NAME"), "Mine", "the lobby's name");
    check(call<int>("SteamAPI_ISteamMatchmaking_GetLobbyDataCount", lobbies, Mine) == 1, "the data is not one");
    char key[256] = "", value[256] = "";
    check(yes("SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex", lobbies, Mine, 0, key, int(sizeof key), value, int(sizeof value)), "there is no first datum");
    same(value, "Mine", "the first datum");
    call<void>("SteamAPI_ISteamMatchmaking_SetLobbyMemberData", lobbies, Mine, "ready", "yes");
    same(call<const char*>("SteamAPI_ISteamMatchmaking_GetLobbyMemberData", lobbies, Mine, Me, "ready"), "yes", "one's own datum");
    check(yes("SteamAPI_ISteamMatchmaking_SetLobbyJoinable", lobbies, Mine, false), "it could not be shut");
    check(call<int>("SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit", lobbies, Mine) == 4, "shutting it changed the limit");
    check(yes("SteamAPI_ISteamMatchmaking_DeleteLobbyData", lobbies, Mine, "name"), "the datum stays");
    same(call<const char*>(get, lobbies, Mine, "name"), "", "what was taken away");
    check(yes("SteamAPI_ISteamMatchmaking_SendLobbyChatMsg", lobbies, Mine, static_cast<const void*>("hello"), 6), "nothing could be said");
    const bool came = wait([&] { return said.heard > 0; });
    check(came, "what was said does not come");
    if (came) {
        u64 who = 0;
        int kind = 0;
        char words[16] = "";
        const int size = call<int>("SteamAPI_ISteamMatchmaking_GetLobbyChatEntry", lobbies, Mine, int(said.last<LobbyChatMsg>()->number), &who, static_cast<void*>(words), int(sizeof words), &kind);
        check(size == 6 && who == Me && kind == 1, "what was said is %d bytes of another", size);
        same(words, "hello", "what was said");
    }
    if (sockets) {
        const int socket = call<int>("SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2P", sockets, 0, 0, static_cast<const void*>(nullptr));
        check(socket != 0, "there is no socket to wait on");
        check(yes("SteamAPI_ISteamNetworkingSockets_CloseListenSocket", sockets, socket), "it cannot be closed");
    }

    call<void>("SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter", lobbies, "name", "Theirs", 0);
    LobbyMatchList list{};
    if (!result(call<u64>("SteamAPI_ISteamMatchmaking_RequestLobbyList", lobbies), 510, list, "looking for lobbies")) return;
    check(list.count == 1 && call<u64>("SteamAPI_ISteamMatchmaking_GetLobbyByIndex", lobbies, 0) == Theirs, "another lobby was found");
    same(call<const char*>(get, lobbies, Theirs, "name"), "Theirs", "the name of the lobby found");
    LobbyEnter in{};
    if (!result(call<u64>("SteamAPI_ISteamMatchmaking_JoinLobby", lobbies, Theirs), 504, in, "joining")) return;
    check(in.response == 1 && call<int>("SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", lobbies, Theirs) == 2, "there are not two in it");
    check(call<u64>("SteamAPI_ISteamMatchmaking_GetLobbyOwner", lobbies, Theirs) == Friend, "it is somebody else's");
    check(call<u64>("SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex", lobbies, Theirs, 0) == Friend, "the first in it is another");
    same(call<const char*>("SteamAPI_ISteamMatchmaking_GetLobbyMemberData", lobbies, Theirs, Friend, "ready"), "1", "the other's datum");
    check(!yes("SteamAPI_ISteamMatchmaking_SetLobbyData", lobbies, Theirs, "name", "x"), "data of another's lobby was set");
    call<void>("SteamAPI_ISteamMatchmaking_LeaveLobby", lobbies, Theirs);
    check(call<u64>("SteamAPI_ISteamMatchmaking_GetLobbyOwner", lobbies, Theirs) == 0, "it was not left");
    for (Listener* one : {&created, &entered, &changed, &said, &listed}) call<void>("SteamAPI_UnregisterCallback", static_cast<void*>(one));
}

int main(int count, char** arguments) {
    if (count != 4) return 2;
    out = fopen(arguments[3], "w");
    if (!out) return 2;
    setvbuf(out, nullptr, _IONBF, 0);
    library = LoadLibraryA(arguments[1]);
    const Release* release = nullptr;
    for (const Release& one : releases)
        if (one.number == atoi(arguments[2])) release = &one;
    check(library, "the library does not load: %lu", GetLastError());
    if (library && release) {
        check(!yes("SteamAPI_RestartAppIfNecessary", App), "the game is to be started by Steam");
        const ULONGLONG before = GetTickCount64();
        if (begin()) {
            fprintf(out, "begun in %llu ms\n", GetTickCount64() - before);
            const int user = call<int>("SteamAPI_GetHSteamUser"), pipe = call<int>("SteamAPI_GetHSteamPipe");
            void* client = call<void*>("SteamInternal_CreateInterface", release->client);
            check(client && user && pipe, "there is no client");
            auto part = [&](const char* name, const char* version) {
                void* found = call<void*>((std::string("SteamAPI_ISteamClient_GetISteam") + name).c_str(), client, user, pipe, version);
                check(found, "there is no %s", version);
                return found;
            };
            utils = call<void*>("SteamAPI_ISteamClient_GetISteamUtils", client, pipe, release->utils);
            check(utils, "there is no %s", release->utils);
            void *who = part("User", release->user), *friends = part("Friends", release->friends), *apps = part("Apps", release->apps);
            void *numbers = part("UserStats", release->stats), *files = part("RemoteStorage", release->storage), *items = part("UGC", release->workshop);
            account(who, friends);
            game(apps);
            stats(numbers, *release);
            storage(files);
            tickets(who, *release);
            workshop(items, *release);
            void* matchmaking = part("Matchmaking", "SteamMatchMaking009");
            // Older libraries have no such sockets with these arguments.
            void* sockets = release->number > 138 ? part("GenericInterface", release->number > 151 ? "SteamNetworkingSockets012" : "SteamNetworkingSockets009") : nullptr;
            lobbies(matchmaking, sockets);
            // What ours has no answer to does no harm, and the app hears of it.
            void* networking = part("Networking", release->number > 138 ? "SteamNetworking006" : "SteamNetworking005");
            check(!yes("SteamAPI_ISteamNetworking_SendP2PPacket", networking, Friend, static_cast<const void*>("x"), 1u, 2, 0), "something was sent to nobody");
            // How long it takes to ask when there is nothing to hear, which a game does with every picture.
            LARGE_INTEGER start, end, rate;
            QueryPerformanceFrequency(&rate);
            QueryPerformanceCounter(&start);
            for (int n = 0; n < 100000; n++) call<void>("SteamAPI_RunCallbacks");
            QueryPerformanceCounter(&end);
            fprintf(out, "asking for news takes %.0f ns\n", double(end.QuadPart - start.QuadPart) * 1e9 / double(rate.QuadPart) / 100000);
            call<void>("SteamAPI_Shutdown");
        }
    }
    fprintf(out, "%d of %d wrong\n", failures, checks);
    fclose(out);
    return failures != 0;
}
