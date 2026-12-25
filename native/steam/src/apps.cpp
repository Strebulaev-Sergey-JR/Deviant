// The game itself: that it is owned, what was bought with it, and how it was started.
#include "calls.h"

namespace {

const Addition* addition(u32 app) {
    for (const Addition& one : game.additions)
        if (one.id == app) return &one;
    return nullptr;
}

int install(const std::string& folder, char* into, int size) {
    if (folder.empty()) return 0;
    copy(folder, into, size);
    return int(folder.size()) + 1;
}

}  // namespace

void takeGame(Reader& in) {
    game.id = in.take<u32>();
    game.build = in.take<i32>();
    game.language = in.text();
    game.languages = in.text();
    game.shown = in.text();
    game.folder = in.text();
    game.arguments = in.text();
    game.saves = in.text();
    game.data = in.text();
    game.room = in.take<u64>();
    game.unsent.clear();
    for (u32 n = in.count(); n; n--) game.unsent.push_back(in.text());
    game.owner = in.take<u64>();
    game.bought = in.take<u32>();
    game.owned = in.take<u8>();
    game.freeWeekend = in.take<u8>();
    game.lowViolence = in.take<u8>();
    game.additions.clear();
    for (u32 n = in.count(); n; n--) {
        const u32 id = in.take<u32>();
        std::string name = in.text();
        const bool owned = in.take<u8>(), installed = in.take<u8>();
        game.additions.push_back({id, std::move(name), owned, installed});
    }
    game.depots.clear();
    for (u32 n = in.count(); n; n--) game.depots.push_back(in.take<u32>());
    game.others.clear();
    for (u32 n = in.count(); n; n--) game.others.push_back(in.take<u32>());
}

bool Apps::BIsSubscribed() {
    Locked lock;
    return game.owned;
}
bool Apps::BIsLowViolence() {
    Locked lock;
    return game.lowViolence;
}
bool Apps::BIsCybercafe() { return false; }
bool Apps::BIsVACBanned() { return false; }
const char* Apps::GetCurrentGameLanguage() {
    Locked lock;
    return keep(game.language);
}
const char* Apps::GetAvailableGameLanguages() {
    Locked lock;
    return keep(game.languages);
}

bool Apps::BIsSubscribedApp(int app) {
    Locked lock;
    if (u32(app) == game.id) return game.owned;
    if (const Addition* found = addition(u32(app))) return found->owned;
    return std::find(game.others.begin(), game.others.end(), u32(app)) != game.others.end();
}
bool Apps::BIsDlcInstalled(int app) {
    Locked lock;
    const Addition* found = addition(u32(app));
    return found && found->owned && found->installed;
}
int Apps::GetEarliestPurchaseUnixTime(int app) {
    Locked lock;
    return !app || u32(app) == game.id ? int(game.bought) : 0;
}
bool Apps::BIsSubscribedFromFreeWeekend() {
    Locked lock;
    return game.freeWeekend;
}

int Apps::GetDLCCount() {
    Locked lock;
    return int(game.additions.size());
}
bool Apps::BGetDLCDataByIndex(int n, u32* app, bool* available, char* name, int size) {
    Locked lock;
    if (n < 0 || size_t(n) >= game.additions.size()) return false;
    const Addition& one = game.additions[size_t(n)];
    if (app) *app = one.id;
    if (available) *available = true;
    copy(one.name, name, size);
    return true;
}

// The app installs what everybody gets, and no other branch of a game.
bool Apps::GetCurrentBetaName(char* into, int size) {
    copy("public", into, size);
    return false;
}

int Apps::GetInstalledDepots(u32* into, int count) {
    Locked lock;
    int given = 0;
    if (into)
        for (const u32 depot : game.depots)
            if (given < count) into[given++] = depot;
    return given;
}
int Apps::GetInstalledDepots(int app, u32* into, int count) {
    if (app != Utils::GetAppID()) return 0;
    return GetInstalledDepots(into, count);
}

int Apps::GetAppInstallDir(int app, char* into, int size) {
    Locked lock;
    const Addition* found = addition(u32(app));
    // What is bought for a game lies in the game's own folder.
    return u32(app) == game.id || (found && found->installed) ? install(game.folder, into, size) : 0;
}
bool Apps::BIsAppInstalled(int app) { return app == Utils::GetAppID() || BIsDlcInstalled(app); }
u64 Apps::GetAppOwner() {
    Locked lock;
    return game.owner;
}

// Nothing starts a game with words from outside here.
const char* Apps::GetLaunchQueryParam(const char*) { return ""; }
bool Apps::GetDlcDownloadProgress(int, u64* done, u64* all) {
    if (done) *done = 0;
    if (all) *all = 0;
    return false;
}
int Apps::GetAppBuildId() {
    Locked lock;
    return game.build;
}
int Apps::GetLaunchCommandLine(char* into, int size) {
    copy("", into, size);
    return 0;
}
bool Apps::BIsSubscribedFromFamilySharing() {
    Locked lock;
    return game.owned && game.owner && game.owner != account.id;
}
bool Apps::BIsTimedTrial(u32* allowed, u32* played) {
    if (allowed) *allowed = 0;
    if (played) *played = 0;
    return false;
}
