// The tables a game calls through, made from layouts.txt, and the doors of the library.
#include "calls.h"

#include <mutex>

static_assert(sizeof(Bytes<20>) == 20 && alignof(Bytes<20>) == 1);

void missed(int which);

#include "tables.inc"

namespace {
constexpr int Missing = sizeof missingNames / sizeof *missingNames;
std::atomic<bool> reported[Missing];
}  // namespace

const void* face(const char* version) {
    if (!version) return nullptr;
    for (const Version& known : versions)
        if (!strcmp(known.name, version)) return &known.face;
    return nullptr;
}

void missed(const char* what) { send(Missed, Writer().text(what)); }

void missed(int which) {
    // Once is enough to know, and a game may ask every picture.
    if (!reported[which].load(std::memory_order_relaxed) && !reported[which].exchange(true)) missed(missingNames[which]);
}

static const void* given(int pipe, const char* version) {
    if (!openPipe(pipe)) return nullptr;
    const void* found = face(version);
    if (!found && version) missed((std::string("version ") + version).c_str());
    return found;
}

int Client::CreateSteamPipe() { return connectApp() ? newPipe() : 0; }
bool Client::BReleaseSteamPipe(int pipe) { return closePipe(pipe); }
int Client::CreateGlobalUser(int* pipe) {
    const int made = CreateSteamPipe();
    if (pipe) *pipe = made;
    return made ? 1 : 0;
}
int Client::ConnectToGlobalUser(int pipe) {
    if (!openPipe(pipe)) return 0;
    Locked lock;
    // Steam lets nobody in who does not own the game.
    return account.id && (!game.id || game.owned) ? 1 : 0;
}
void Client::ReleaseUser(int, int) {}
const void* Client::GetISteamUser(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamGameServer(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamFriends(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamUtils(int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamMatchmaking(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamApps(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamMasterServerUpdater(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamMatchmakingServers(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamGenericInterface(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamUserStats(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamGameServerStats(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamNetworking(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamRemoteStorage(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamScreenshots(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamGameSearch(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamHTTP(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamUnifiedMessages(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::DEPRECATED_GetISteamUnifiedMessages(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamController(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamUGC(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamAppList(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamMusic(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamMusicRemote(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamHTMLSurface(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamInventory(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamVideo(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamParentalSettings(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamInput(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamParties(int, int pipe, const char* version) { return given(pipe, version); }
const void* Client::GetISteamRemotePlay(int, int pipe, const char* version) { return given(pipe, version); }
int Client::GetIPCCallCount() { return 0; }
bool Client::BShutdownIfAllPipesClosed() { return false; }

extern "C" {

const void* CreateInterface(const char* version, int* outcome) {
    const void* found = face(version);
    if (outcome) *outcome = found ? 0 : 1;
    return found;
}

bool Steam_IsKnownInterface(const char* version) { return face(version); }
void Steam_NotifyMissingInterface(int, const char* version) {
    if (version) missed((std::string("version ") + version).c_str());
}
int Steam_CreateSteamPipe() { return Client::CreateSteamPipe(); }
bool Steam_BReleaseSteamPipe(int pipe) { return closePipe(pipe); }
int Steam_ConnectToGlobalUser(int pipe) { return Client::ConnectToGlobalUser(pipe); }
int Steam_CreateGlobalUser(int* pipe) { return Client::CreateGlobalUser(pipe); }
int Steam_CreateLocalUser(int* pipe, int) {
    // A server for others to play on: not something to run beside a game on a phone.
    if (pipe) *pipe = 0;
    missed("Client::CreateLocalUser");
    return 0;
}
void Steam_ReleaseUser(int, int) {}
bool Steam_BConnected(int, int) { return User::BLoggedOn(); }
bool Steam_BLoggedOn(int, int) { return User::BLoggedOn(); }
void Steam_LogOn(int, int, u64) {}
void Steam_LogOff(int, int) {}
void Steam_SetLocalIPBinding(u32, u16) {}
void Steam_ReleaseThreadLocalMemory(bool) {}
int Steam_InitiateGameConnection(int, int, void*, int, u64, int, u32, u16, bool) {
    missed("User::InitiateGameConnection");
    return 0;
}
void Steam_TerminateGameConnection(int, int, u32, u16) {}

// What a game says for the report of its crash goes nowhere: nobody here sends such a report.
void Breakpad_SteamMiniDumpInit(u32, const char*, const char*) {}
void Breakpad_SteamSendMiniDump(void*, u32) {}
void Breakpad_SteamSetAppID(u32) {}
void Breakpad_SteamSetSteamID(u64) {}
void Breakpad_SteamWriteMiniDumpSetComment(const char*) {}
void Breakpad_SteamWriteMiniDumpUsingExceptionInfoWithBuildId(u32, void*, u32) {}
}
