// The calls ours has an answer to. make.py puts each into the tables of every version that has it;
// all others answer with nothing and are reported.
#pragma once
#include "steam.h"

struct Client {
    static int CreateSteamPipe();
    static bool BReleaseSteamPipe(int pipe);
    static int CreateGlobalUser(int* pipe);
    static int ConnectToGlobalUser(int pipe);
    static void ReleaseUser(int pipe, int user);
    static const void* GetISteamUser(int user, int pipe, const char* version);
    static const void* GetISteamGameServer(int user, int pipe, const char* version);
    static const void* GetISteamFriends(int user, int pipe, const char* version);
    static const void* GetISteamUtils(int pipe, const char* version);
    static const void* GetISteamMatchmaking(int user, int pipe, const char* version);
    static const void* GetISteamApps(int user, int pipe, const char* version);
    static const void* GetISteamMasterServerUpdater(int user, int pipe, const char* version);
    static const void* GetISteamMatchmakingServers(int user, int pipe, const char* version);
    static const void* GetISteamGenericInterface(int user, int pipe, const char* version);
    static const void* GetISteamUserStats(int user, int pipe, const char* version);
    static const void* GetISteamGameServerStats(int user, int pipe, const char* version);
    static const void* GetISteamNetworking(int user, int pipe, const char* version);
    static const void* GetISteamRemoteStorage(int user, int pipe, const char* version);
    static const void* GetISteamScreenshots(int user, int pipe, const char* version);
    static const void* GetISteamGameSearch(int user, int pipe, const char* version);
    static const void* GetISteamHTTP(int user, int pipe, const char* version);
    static const void* GetISteamUnifiedMessages(int user, int pipe, const char* version);
    static const void* DEPRECATED_GetISteamUnifiedMessages(int user, int pipe, const char* version);
    static const void* GetISteamController(int user, int pipe, const char* version);
    static const void* GetISteamUGC(int user, int pipe, const char* version);
    static const void* GetISteamAppList(int user, int pipe, const char* version);
    static const void* GetISteamMusic(int user, int pipe, const char* version);
    static const void* GetISteamMusicRemote(int user, int pipe, const char* version);
    static const void* GetISteamHTMLSurface(int user, int pipe, const char* version);
    static const void* GetISteamInventory(int user, int pipe, const char* version);
    static const void* GetISteamVideo(int user, int pipe, const char* version);
    static const void* GetISteamParentalSettings(int user, int pipe, const char* version);
    static const void* GetISteamInput(int user, int pipe, const char* version);
    static const void* GetISteamParties(int user, int pipe, const char* version);
    static const void* GetISteamRemotePlay(int user, int pipe, const char* version);
    static int GetIPCCallCount();
    static bool BShutdownIfAllPipesClosed();
};

struct User {
    static int GetHSteamUser();
    static bool BLoggedOn();
    static bool BConnected();
    static u64 GetSteamID();
    static bool GetUserDataFolder(char* into, int size);
    static int GetAvailableVoice(u32* packed, u32* raw);
    static int GetAvailableVoice(u32* packed, u32* raw, int rate);
    static int GetVoice(u8 packed, void* into, int size, u32* written, u8 raw, void* rawInto, int rawSize, u32* rawWritten);
    static int GetVoice(u8 packed, void* into, int size, u32* written, u8 raw, void* rawInto, int rawSize, u32* rawWritten, int rate);
    static int GetVoiceOptimalSampleRate();
    static int GetAuthSessionTicket(void* into, int size, u32* written);
    static int GetAuthSessionTicket(void* into, int size, u32* written, const void* whom);
    static int GetAuthTicketForWebApi(const char* service);
    static void CancelAuthTicket(int ticket);
    static bool BIsBehindNAT();
    static u64 RequestEncryptedAppTicket(const void* data, int size);
    static bool GetEncryptedAppTicket(void* into, int size, u32* written);
    static bool BIsPhoneVerified();
    static bool BIsTwoFactorEnabled();
};

struct Utils {
    static int GetSecondsSinceAppActive();
    static int GetSecondsSinceComputerActive();
    static int GetConnectedUniverse();
    static int GetServerRealTime();
    static const char* GetIPCountry();
    static bool GetImageSize(int picture, u32* width, u32* height);
    static bool GetImageRGBA(int picture, u8* into, int size);
    static int GetCurrentBatteryPower();
    static int GetAppID();
    static bool IsAPICallCompleted(u64 call, bool* failed);
    static int GetAPICallFailureReason(u64 call);
    static bool GetAPICallResult(u64 call, void* into, int size, int id, bool* failed);
    static int GetIPCCallCount();
    static const char* GetSteamUILanguage();
    static bool InitFilterText();
    static bool InitFilterText(int options);
    static int FilterText(char* into, int size, const char* text, u8 legalOnly);
    static int FilterText(int context, u64 from, const char* text, char* into, int size);
};

struct Friends {
    static const char* GetPersonaName();
    static int GetPersonaState();
    static int GetFriendCount();
    static int GetFriendCount(int kinds);
    static u64 GetFriendByIndex(int n);
    static u64 GetFriendByIndex(int n, int kinds);
    static int GetFriendRelationship(u64 user);
    static int GetFriendPersonaState(u64 user);
    static const char* GetFriendPersonaName(u64 user);
    static bool GetFriendGamePlayed(u64 user, void* into);
    static const char* GetFriendPersonaNameHistory(u64 user, int n);
    static const char* GetPlayerNickname(u64 user);
    static bool HasFriend(u64 user);
    static bool HasFriend(u64 user, int kinds);
    static int GetClanCount();
    static u64 GetClanByIndex(int n);
    static const char* GetClanName(u64 clan);
    static const char* GetClanTag(u64 clan);
    static int GetSmallFriendAvatar(u64 user);
    static int GetMediumFriendAvatar(u64 user);
    static int GetLargeFriendAvatar(u64 user);
    static bool RequestUserInformation(u64 user, u8 nameOnly);
    static bool SetRichPresence(const char* key, const char* value);
    static void ClearRichPresence();
    static const char* GetFriendRichPresence(u64 user, const char* key);
    static int GetFriendRichPresenceKeyCount(u64 user);
    static const char* GetFriendRichPresenceKeyByIndex(u64 user, int n);
};

struct Apps {
    static bool BIsSubscribed();
    static bool BIsLowViolence();
    static bool BIsCybercafe();
    static bool BIsVACBanned();
    static const char* GetCurrentGameLanguage();
    static const char* GetAvailableGameLanguages();
    static bool BIsSubscribedApp(int app);
    static bool BIsDlcInstalled(int app);
    static int GetEarliestPurchaseUnixTime(int app);
    static bool BIsSubscribedFromFreeWeekend();
    static int GetDLCCount();
    static bool BGetDLCDataByIndex(int n, u32* app, bool* available, char* name, int size);
    static bool GetCurrentBetaName(char* into, int size);
    static int GetInstalledDepots(u32* into, int count);
    static int GetInstalledDepots(int app, u32* into, int count);
    static int GetAppInstallDir(int app, char* into, int size);
    static bool BIsAppInstalled(int app);
    static u64 GetAppOwner();
    static const char* GetLaunchQueryParam(const char* key);
    static bool GetDlcDownloadProgress(int app, u64* done, u64* all);
    static int GetAppBuildId();
    static int GetLaunchCommandLine(char* into, int size);
    static bool BIsSubscribedFromFamilySharing();
    static bool BIsTimedTrial(u32* allowed, u32* played);
};

struct UserStats {
    static bool RequestCurrentStats();
    static bool GetStatInt(const char* name, i32* into);
    static bool GetStatFloat(const char* name, float* into);
    static bool SetStatInt(const char* name, int value);
    static bool SetStatFloat(const char* name, float value);
    static bool GetAchievement(const char* name, bool* got);
    static bool SetAchievement(const char* name);
    static bool ClearAchievement(const char* name);
    static bool GetAchievementAndUnlockTime(const char* name, bool* got, u32* when);
    static bool StoreStats();
    static int GetAchievementIcon(const char* name);
    static const char* GetAchievementDisplayAttribute(const char* name, const char* what);
    static bool IndicateAchievementProgress(const char* name, int now, int all);
    static int GetNumAchievements();
    static const char* GetAchievementName(int n);
    static u64 RequestUserStats(u64 user);
    static bool GetUserStatInt(u64 user, const char* name, i32* into);
    static bool GetUserStatFloat(u64 user, const char* name, float* into);
    static bool GetUserAchievement(u64 user, const char* name, bool* got);
    static bool GetUserAchievementAndUnlockTime(u64 user, const char* name, bool* got, u32* when);
    static bool ResetAllStats(u8 achievementsToo);
    static u64 FindOrCreateLeaderboard(const char* name, int order, int kind);
    static u64 FindLeaderboard(const char* name);
    static const char* GetLeaderboardName(u64 board);
    static int GetLeaderboardEntryCount(u64 board);
    static int GetLeaderboardSortMethod(u64 board);
    static int GetLeaderboardDisplayType(u64 board);
    static u64 DownloadLeaderboardEntries(u64 board, int which, int first, int last);
    static u64 DownloadLeaderboardEntriesForUsers(u64 board, const u64* users, int count);
    static bool GetDownloadedLeaderboardEntry(u64 entries, int n, void* into, i32* details, int most);
    static bool GetDownloadedLeaderboardEntryShort(u64 entries, int n, void* into, i32* details, int most);
    static u64 UploadLeaderboardScore(u64 board, int score, const i32* details, int count);
    static u64 UploadLeaderboardScore(u64 board, int method, int score, const i32* details, int count);
    static u64 GetNumberOfCurrentPlayers();
    static u64 RequestGlobalAchievementPercentages();
    static int GetMostAchievedAchievementInfo(char* name, int size, float* share, bool* got);
    static int GetNextMostAchievedAchievementInfo(int before, char* name, int size, float* share, bool* got);
    static bool GetAchievementAchievedPercent(const char* name, float* share);
    static bool GetAchievementProgressLimitsInt(const char* name, i32* least, i32* most);
    static bool GetAchievementProgressLimitsFloat(const char* name, float* least, float* most);
};

struct RemoteStorage {
    static bool FileWrite(const char* name, const void* data, int size);
    static int GetFileSize(const char* name);
    static int FileRead(const char* name, void* into, int size);
    static bool FileDelete(const char* name);
    static bool FileExists(const char* name);
    static bool FilePersisted(const char* name);
    static u64 GetFileTimestamp(const char* name);
    static int GetSyncPlatforms(const char* name);
    static int GetFileCount();
    static const char* GetFileNameAndSize(int n, i32* size);
    static bool GetQuota(i32* all, i32* left);
    static bool GetQuotaInt64(u64* all, u64* left);
    static bool IsCloudEnabledForAccount();
    static bool IsCloudEnabledForApp();
    static void SetCloudEnabledForApp(u8 on);
    static u64 FileWriteStreamOpen(const char* name);
    static bool FileWriteStreamWriteChunk(u64 stream, const void* data, int size);
    static bool FileWriteStreamClose(u64 stream);
    static bool FileWriteStreamCancel(u64 stream);
    static u64 FileWriteAsync(const char* name, const void* data, int size);
    static u64 FileReadAsync(const char* name, int from, int size);
    static bool FileReadAsyncComplete(u64 call, void* into, int size);
    static bool BeginFileWriteBatch();
    static bool EndFileWriteBatch();
};

struct UGC {
    static int GetNumSubscribedItems();
    static int GetNumSubscribedItems(u8 all);
    static int GetSubscribedItems(u64* into, int count);
    static int GetSubscribedItems(u64* into, int count, u8 all);
    static int GetItemState(u64 item);
    static bool GetItemInstallInfo(u64 item, u64* size, char* folder, int room);
    static bool GetItemInstallInfoBool(u64 item, u64* size, char* folder, int room, bool* old);
    static bool GetItemInstallInfo(u64 item, u64* size, char* folder, int room, u32* when);
    static bool GetItemUpdateInfo(u64 item, bool* needed, bool* running, u64* done, u64* all);
    static bool GetItemDownloadInfo(u64 item, u64* done, u64* all);
};

// No controller is Steam's here: the game sees the phone's own as Windows shows them.
struct Input {
    static bool Init();
    static bool Init(u8 bySelf);
    static bool Shutdown();
};
struct Controller {
    static bool Init();
    static bool Init(const char* file);
    static bool Shutdown();
};

struct Matchmaking {
    static u64 RequestLobbyList();
    static void AddRequestLobbyListFilter(const char* key, const char* value);
    static void AddRequestLobbyListStringFilter(const char* key, const char* value, int comparison);
    static void AddRequestLobbyListNumericalFilter(const char* key, int value, int comparison);
    static void AddRequestLobbyListNearValueFilter(const char* key, int value);
    static void AddRequestLobbyListSlotsAvailableFilter();
    static void AddRequestLobbyListFilterSlotsAvailable(int slots);
    static void AddRequestLobbyListDistanceFilter(int distance);
    static void AddRequestLobbyListResultCountFilter(int most);
    static u64 GetLobbyByIndex(int n);
    static u64 CreateLobby(int type, int limit);
    static u64 CreateLobby(int type);
    static u64 CreateLobby(u8 unlisted);
    static u64 CreateLobby(u64 game, u8 unlisted);
    static u64 JoinLobby(u64 lobby);
    static void LeaveLobby(u64 lobby);
    static bool InviteUserToLobby(u64 lobby, u64 user);
    static int GetNumLobbyMembers(u64 lobby);
    static u64 GetLobbyMemberByIndex(u64 lobby, int n);
    static const char* GetLobbyData(u64 lobby, const char* key);
    static bool SetLobbyData(u64 lobby, const char* key, const char* value);
    static int GetLobbyDataCount(u64 lobby);
    static bool GetLobbyDataByIndex(u64 lobby, int n, char* key, int keyRoom, char* value, int valueRoom);
    static bool DeleteLobbyData(u64 lobby, const char* key);
    static const char* GetLobbyMemberData(u64 lobby, u64 user, const char* key);
    static bool SetLobbyMemberData(u64 lobby, const char* key, const char* value);
    static bool SendLobbyChatMsg(u64 lobby, const void* words, int size);
    static int GetLobbyChatEntry(u64 lobby, int number, u64* user, void* into, int size, int* kind);
    static bool RequestLobbyData(u64 lobby);
    static bool SetLobbyMemberLimit(u64 lobby, int limit);
    static int GetLobbyMemberLimit(u64 lobby);
    static bool SetLobbyType(u64 lobby, int type);
    static bool SetLobbyJoinable(u64 lobby, u8 joinable);
    static u64 GetLobbyOwner(u64 lobby);
    static bool SetLobbyOwner(u64 lobby, u64 user);
};

// Nothing here carries what players send each other. A socket that waits for others to connect can
// be had all the same, as a game opens one when it is played alone too.
struct NetworkingSockets {
    static int CreateListenSocketP2P(int port);
    static int CreateListenSocketP2P(int port, int count, const void* options);
    static bool CloseListenSocket(int socket);
};

struct NetworkingUtils {
    static u64 GetLocalTimestamp();
};

struct Screenshots {
    static void HookScreenshots(u8 on);
    static bool IsScreenshotsHooked();
};
