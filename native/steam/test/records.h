// What a game reads out of the records it is told, as it was laid out for it. layout.py compares
// each with the one of the same name in Valve's headers.
#pragma once
#include <stdint.h>

#pragma pack(push, 8)
struct LobbyEnter {
    uint64_t lobby;
    uint32_t permissions;
    bool locked;
    uint32_t response;
};
struct LobbyDataUpdate {
    uint64_t lobby, member;
    uint8_t success;
};
struct LobbyChatUpdate {
    uint64_t lobby, user, by;
    uint32_t change;
};
struct LobbyChatMsg {
    uint64_t lobby, user;
    uint8_t kind;
    uint32_t number;
};
struct LobbyMatchList {
    uint32_t count;
};
struct LobbyKicked {
    uint64_t lobby, by;
    uint8_t disconnected;
};
struct LobbyCreated {
    int32_t result;
    uint64_t lobby;
};
struct SteamServersDisconnected {
    int32_t result;
};
struct EncryptedAppTicketResponse {
    int32_t result;
};
struct GetAuthSessionTicketResponse {
    uint32_t ticket;
    int32_t result;
};
struct GetTicketForWebApiResponse {
    uint32_t ticket;
    int32_t result;
    int32_t size;
    uint8_t data[2560];
};
struct PersonaStateChange {
    uint64_t user;
    int32_t changed;
};
struct AvatarImageLoaded {
    uint32_t user[2];
    int32_t picture, width, height;
};
struct UserStatsReceived {
    uint64_t game;
    int32_t result;
    uint32_t user[2];
};
struct UserStatsStored {
    uint64_t game;
    int32_t result;
};
struct UserAchievementStored {
    uint64_t game;
    bool group;
    char name[128];
    uint32_t now, all;
};
struct LeaderboardFindResult {
    uint64_t board;
    uint8_t found;
};
struct LeaderboardScoresDownloaded {
    uint64_t board, entries;
    int32_t count;
};
struct LeaderboardScoreUploaded {
    uint8_t success;
    uint64_t board;
    int32_t score;
    uint8_t changed;
    int32_t now, before;
};
struct NumberOfCurrentPlayers {
    uint8_t success;
    int32_t players;
};
struct UserAchievementIconFetched {
    uint32_t game[2];
    char name[128];
    bool got;
    int32_t picture;
};
struct GlobalAchievementPercentagesReady {
    uint64_t game;
    int32_t result;
};
struct RemoteStorageFileWriteAsyncComplete {
    int32_t result;
};
struct RemoteStorageFileReadAsyncComplete {
    uint64_t call;
    int32_t result;
    uint32_t from, count;
};
struct LeaderboardEntry {
    uint32_t user[2];
    int32_t rank, score, details;
    uint64_t attached;
};
#pragma pack(pop)
