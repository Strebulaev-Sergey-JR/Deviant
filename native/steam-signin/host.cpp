/*
 * A trial: Valve's own client library, unchanged, hosted by this small program in place of
 * steam.exe and its window. It signs the player in with the sign-in made in the app, says where the
 * library is so that a game finds a running Steam, starts the game and stays for as long as it runs.
 * A program for x86-64, as the library it loads is.
 *
 * What to do is in PLAN, as for the waiter: "client=" is the folder of Valve's client, "state=" the
 * file that tells the app how far this is, "seconds=" how long to wait for the sign-on, "program="
 * the game's command line, "folder=" where it runs, and every "set NAME=VALUE" a variable for it.
 * Who signs in comes in SECRET, three lines (account, Steam id, token), mixed with what is in the
 * variable GAMEDECK_PAD, so that neither says anything alone.
 *
 * What it relies on, none of it copied from anybody's code:
 *  - the exported functions Steam_CreateGlobalUser, Steam_BGetCallback, Steam_FreeLastCallback,
 *    Steam_LogOff, Steam_ReleaseUser and Steam_BReleaseSteamPipe, long known from public headers;
 *  - the engine interface CLIENTENGINE_INTERFACE_VERSION005 and that GetIClientUser is its ninth
 *    function (public descriptions of it, and confirmed in the library itself);
 *  - nothing else about layouts: where each function of IClientUser stands is read at run time out
 *    of the library, whose stubs for calls between processes carry the name of each function. Where
 *    anything is not as expected, nothing is called and the game starts without Steam.
 *
 * LOG says how far it got. Neither it nor anything else here ever holds the account or the token.
 */
#include <windows.h>
#include <tlhelp32.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static const char PLAN[] = "C:\\gamedeck-play.txt";
static const char SECRET[] = "C:\\gamedeck-host-signin.txt";
static const char LOG[] = "C:\\gamedeck-host.log";
static const char ACTIVE[] = "Software\\Valve\\Steam\\ActiveProcess";

/* The function of the engine that gives the player's part of it, counted from nothing. */
static const int GET_USER = 8;

/* What the library tells without being asked. */
enum { CONNECTED = 101, CONNECT_FAILURE = 102, DISCONNECTED = 103 };

struct Callback {
    int user;
    int id;
    const uint8_t *data;
    int size;
};

typedef void *(*CreateInterfaceFn)(const char *, int *);
typedef int (*CreateGlobalUserFn)(int *);
typedef bool (*GetCallbackFn)(int, Callback *);
typedef void (*PipeFn)(int);
typedef void (*UserFn)(int, int);
typedef bool (*ReleasePipeFn)(int);

/* Member functions are called like any other on this processor, the object first. */
typedef void *(*GetUserFn)(void *, int, int);
typedef int (*LogOnFn)(void *, uint64_t);
typedef bool (*LoggedOnFn)(void *);
typedef void (*SetTokenFn)(void *, const char *, const char *);

static void note(const char *format, ...)
{
    FILE *log = fopen(LOG, "a");
    if (!log) return;
    va_list list;
    va_start(list, format);
    vfprintf(log, format, list);
    va_end(list);
    fputc('\n', log);
    fclose(log);
}

/* --- The plan --- */

static std::vector<std::wstring> plan;

static bool read_file(const char *path, std::string &into)
{
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    char part[4096];
    size_t count;
    while ((count = fread(part, 1, sizeof(part), file)) > 0) into.append(part, count);
    fclose(file);
    return true;
}

static std::wstring wide(const std::string &text)
{
    std::wstring into(text.size(), 0);
    into.resize((size_t)MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), &into[0], (int)into.size()));
    return into;
}

static bool read_plan()
{
    std::string text;
    if (!read_file(PLAN, text)) return false;
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        plan.push_back(wide(text.substr(at, end - at)));
        at = end + 1;
    }
    return true;
}

static std::wstring planned(const wchar_t *name)
{
    for (const auto &line : plan)
        if (!line.compare(0, wcslen(name), name)) return line.substr(wcslen(name));
    return L"";
}

static void tell(const char *text)
{
    const std::wstring path = planned(L"state=");
    FILE *file = path.empty() ? nullptr : _wfopen(path.c_str(), L"wb");
    if (!file) return;
    fputs(text, file);
    fclose(file);
}

/* --- Who signs in --- */

struct Secret {
    std::string account, id, token;
};

static int digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool open_secret(Secret &secret)
{
    std::string mixed, pad(8192, 0);
    const bool read = read_file(SECRET, mixed);
    DeleteFileA(SECRET);
    const DWORD length = GetEnvironmentVariableA("GAMEDECK_PAD", &pad[0], (DWORD)pad.size());
    /* Neither is left to the programs started here. */
    SetEnvironmentVariableA("GAMEDECK_PAD", nullptr);
    if (!read || length >= pad.size() || mixed.size() % 2 || length < mixed.size()) return false;
    std::string plain;
    for (size_t i = 0; i + 1 < mixed.size(); i += 2) {
        const int a = digit(mixed[i]), b = digit(mixed[i + 1]), c = digit(pad[i]), d = digit(pad[i + 1]);
        if (a < 0 || b < 0 || c < 0 || d < 0) return false;
        plain += (char)((a << 4 | b) ^ (c << 4 | d));
    }
    const size_t first = plain.find('\n'), second = first == std::string::npos ? first : plain.find('\n', first + 1);
    if (second != std::string::npos) {
        secret.account = plain.substr(0, first);
        secret.id = plain.substr(first + 1, second - first - 1);
        secret.token = plain.substr(second + 1);
    }
    SecureZeroMemory(&plain[0], plain.size());
    return !secret.account.empty() && !secret.id.empty() && !secret.token.empty();
}

/* --- Where the functions stand --- */

struct Section {
    const uint8_t *at;
    size_t size;
};

static Section section(const uint8_t *base, const char *name)
{
    const auto *dos = (const IMAGE_DOS_HEADER *)base;
    const auto *headers = (const IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER *one = IMAGE_FIRST_SECTION(headers);
    for (int i = 0; i < headers->FileHeader.NumberOfSections; i++, one++)
        if (!strncmp((const char *)one->Name, name, 8)) return {base + one->VirtualAddress, one->Misc.VirtualSize};
    return {nullptr, 0};
}

static bool inside(const Section &in, const uint8_t *at, size_t size)
{
    return in.at && at >= in.at && size <= in.size && at <= in.at + in.size - size;
}

static const uint8_t *find(const Section &in, const void *bytes, size_t size, size_t step)
{
    for (size_t i = 0; size <= in.size && i <= in.size - size; i += step)
        if (!memcmp(in.at + i, bytes, size)) return in.at + i;
    return nullptr;
}

/* The table of functions of a class, found by the name that the compiler left for it. */
static const uint8_t *const *table(const uint8_t *base, const char *type)
{
    const Section data = section(base, ".data"), rdata = section(base, ".rdata");
    const uint8_t *name = find(data, type, strlen(type) + 1, 1);
    if (!name || !rdata.at) return nullptr;
    const uint32_t descriptor = (uint32_t)(name - 16 - base);
    for (size_t i = 0; i + 24 <= rdata.size; i += 4) {
        uint32_t record[6];
        memcpy(record, rdata.at + i, sizeof(record));
        /* A record of a class's type: for the object itself, naming it and saying where it is. */
        if (record[0] != 1 || record[1] || record[3] != descriptor || record[5] != (uint32_t)(rdata.at + i - base)) continue;
        const uint8_t *here = rdata.at + i;
        const uint8_t *pointer = find(rdata, &here, sizeof(here), 8);
        if (pointer) return (const uint8_t *const *)(pointer + 8);
    }
    return nullptr;
}

/* Whether the code of a function takes the address of this text before it ends. */
static bool names(const uint8_t *code, const Section &text, const Section &rdata, const char *name)
{
    const size_t length = strlen(name) + 1;
    for (size_t i = 0; i < 0x300 && inside(text, code + i, 8); i++) {
        if (code[i] == 0xcc && code[i + 1] == 0xcc) break;
        /* lea register, [next instruction + distance] */
        if ((code[i] != 0x48 && code[i] != 0x4c) || code[i + 1] != 0x8d || (code[i + 2] & 0xc7) != 0x05) continue;
        int32_t distance;
        memcpy(&distance, code + i + 3, 4);
        const uint8_t *target = code + i + 7 + distance;
        if (inside(rdata, target, length) && !memcmp(target, name, length)) return true;
    }
    return false;
}

/* The place in the table of the one function with this name, or -1 where there is none or more than one. */
static int slot(const uint8_t *base, const uint8_t *const *functions, const char *name)
{
    const Section text = section(base, ".text"), rdata = section(base, ".rdata");
    int found = -1;
    for (int i = 0; i < 1000 && inside(text, functions[i], 1); i++) {
        if (!names(functions[i], text, rdata, name)) continue;
        if (found >= 0) return -1;
        found = i;
    }
    return found;
}

/* --- The game --- */

static HANDLE job;

static bool start_game()
{
    for (const auto &line : plan) {
        const size_t equals = line.find(L'=');
        if (line.compare(0, 4, L"set ") || equals == std::wstring::npos) continue;
        SetEnvironmentVariableW(line.substr(4, equals - 4).c_str(), line.substr(equals + 1).c_str());
    }
    std::wstring command = planned(L"program=");
    const std::wstring folder = planned(L"folder=");
    if (command.empty()) return false;
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process;
    if (!CreateProcessW(nullptr, &command[0], nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, folder.c_str(), &startup, &process))
        return false;
    /* A game that only starts another and ends is waited for with the other. */
    job = CreateJobObjectW(nullptr, nullptr);
    if (job && !AssignProcessToJobObject(job, process.hProcess)) {
        CloseHandle(job);
        job = nullptr;
    }
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    if (job) CloseHandle(process.hProcess);
    else job = process.hProcess;
    return true;
}

static bool game_runs()
{
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info;
    if (QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, sizeof(info), nullptr))
        return info.ActiveProcesses > 0;
    return WaitForSingleObject(job, 0) == WAIT_TIMEOUT;
}

/* Whether one of the game's programs has loaded Valve's library: it has then found a running Steam. */
static bool game_uses_library()
{
    struct {
        JOBOBJECT_BASIC_PROCESS_ID_LIST list;
        ULONG_PTR more[63];
    } all = {};
    if (!QueryInformationJobObject(job, JobObjectBasicProcessIdList, &all, sizeof(all), nullptr)) return false;
    bool found = false;
    for (DWORD i = 0; i < all.list.NumberOfProcessIdsInList && !found; i++) {
        HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, (DWORD)all.list.ProcessIdList[i]);
        if (list == INVALID_HANDLE_VALUE) continue;
        MODULEENTRY32W entry = {};
        entry.dwSize = sizeof(entry);
        for (BOOL more = Module32FirstW(list, &entry); more && !found; more = Module32NextW(list, &entry))
            found = !_wcsicmp(entry.szModule, L"steamclient64.dll") || !_wcsicmp(entry.szModule, L"steamclient.dll");
        CloseHandle(list);
    }
    return found;
}

/* --- Steam --- */

static GetCallbackFn get_callback;
static PipeFn free_callback;
static int pipe, user;

/* Takes what the library has to tell, and gives the result of a failed connection, or 0. */
static int pump()
{
    Callback told;
    int failure = 0;
    while (get_callback(pipe, &told)) {
        if (told.id == CONNECTED) note("connected to Steam's servers");
        if (told.id == CONNECT_FAILURE && told.size >= 4) {
            memcpy(&failure, told.data, 4);
            note("Steam's servers refused or could not be reached, result %d", failure);
        }
        if (told.id == DISCONNECTED) note("disconnected from Steam's servers");
        free_callback(pipe);
    }
    return failure;
}

static void active(const char *name, DWORD value)
{
    RegSetKeyValueA(HKEY_CURRENT_USER, ACTIVE, name, REG_DWORD, &value, sizeof(value));
}

/* What a game looks up: which program is Steam, and where its libraries are. */
static void announce(const std::wstring &client)
{
    const std::wstring libraries[2][2] = {{L"SteamClientDll", client + L"\\steamclient.dll"},
                                          {L"SteamClientDll64", client + L"\\steamclient64.dll"}};
    for (const auto &library : libraries)
        RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", library[0].c_str(), REG_SZ,
                        library[1].c_str(), (DWORD)((library[1].size() + 1) * sizeof(wchar_t)));
    RegSetKeyValueA(HKEY_CURRENT_USER, ACTIVE, "Universe", REG_SZ, "Public", 7);
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", REG_SZ, client.c_str(),
                    (DWORD)((client.size() + 1) * sizeof(wchar_t)));
    active("ActiveUser", 0);
    active("pid", GetCurrentProcessId());
}

static void (*log_off)(int, int);

static void close_steam(HMODULE library)
{
    active("ActiveUser", 0);
    active("pid", 0);
    if (!user) return;
    if (log_off) {
        log_off(user, pipe);
        for (int i = 0; i < 30; i++, Sleep(100)) pump();
    }
    const auto release = (UserFn)(void *)GetProcAddress(library, "Steam_ReleaseUser");
    const auto close = (ReleasePipeFn)(void *)GetProcAddress(library, "Steam_BReleaseSteamPipe");
    if (release) release(pipe, user);
    if (close) close(pipe);
    user = 0;
    note("closed");
}

static void *player;
static LoggedOnFn logged_on_call;
static uint64_t id;
static bool was_signed_on;

/* Says in the registry who plays, once Steam has taken the sign-in. */
static bool signed_on()
{
    if (was_signed_on) return true;
    if (!player || !logged_on_call(player)) return false;
    was_signed_on = true;
    active("ActiveUser", (DWORD)(id & 0xffffffffu));
    note("signed in");
    return true;
}

/* True where the player is signed on and a game would find that. */
static bool sign_in(Secret &secret, const std::wstring &client, HMODULE &library)
{
    /* It finds what belongs to it from where steam.exe would run. */
    SetCurrentDirectoryW(client.c_str());
    SetDllDirectoryW(client.c_str());
    library = LoadLibraryExW((client + L"\\steamclient64.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!library) {
        note("Valve's library did not load, error %lu", GetLastError());
        return false;
    }
    note("Valve's library loaded");
    const auto *base = (const uint8_t *)library;

    /* All that is needed is looked for first: nothing is called in a library that is not as expected. */
    const uint8_t *const *functions = table(base, ".?AVIClientUserMap@@");
    if (!functions) {
        note("its list of functions for the player is not where expected");
        return false;
    }
    const int set_token = slot(base, functions, "SetLoginToken");
    const int logon = slot(base, functions, "LogOn");
    const int logged_on = slot(base, functions, "BLoggedOn");
    if (set_token < 0 || logon < 0 || logged_on < 0) {
        note("functions not found by name: SetLoginToken %d, LogOn %d, BLoggedOn %d", set_token, logon, logged_on);
        return false;
    }
    note("functions found by name: SetLoginToken %d, LogOn %d, BLoggedOn %d", set_token, logon, logged_on);

    const auto create_interface = (CreateInterfaceFn)(void *)GetProcAddress(library, "CreateInterface");
    const auto create_user = (CreateGlobalUserFn)(void *)GetProcAddress(library, "Steam_CreateGlobalUser");
    get_callback = (GetCallbackFn)(void *)GetProcAddress(library, "Steam_BGetCallback");
    free_callback = (PipeFn)(void *)GetProcAddress(library, "Steam_FreeLastCallback");
    log_off = (void (*)(int, int))(void *)GetProcAddress(library, "Steam_LogOff");
    void *engine = create_interface ? create_interface("CLIENTENGINE_INTERFACE_VERSION005", nullptr) : nullptr;
    if (!engine || !create_user || !get_callback || !free_callback) {
        note("the library lacks the engine or a function: engine %d", engine != nullptr);
        return false;
    }
    announce(client);
    note("creating the global user");
    user = create_user(&pipe);
    if (!user || !pipe) {
        note("the library made no global user");
        user = 0;
        return false;
    }
    note("global user made: the library now serves as Steam");

    const auto get_user = (*(GetUserFn **)engine)[GET_USER];
    void *found = get_user(engine, user, pipe);
    if (!found || *(const uint8_t *const *const *)found != functions) {
        note("the engine did not give the player's part as expected");
        return false;
    }
    player = found;
    void *const *calls = *(void *const **)player;
    logged_on_call = (LoggedOnFn)calls[logged_on];

    id = strtoull(secret.id.c_str(), nullptr, 10);
    note("handing over the sign-in");
    ((SetTokenFn)calls[set_token])(player, secret.token.c_str(), secret.account.c_str());
    SecureZeroMemory(&secret.token[0], secret.token.size());
    const int result = ((LogOnFn)calls[logon])(player, id);
    note("sign-on asked for, result %d", result);

    const int seconds = _wtoi(planned(L"seconds=").c_str());
    for (int i = 0; i < seconds * 5; i++, Sleep(200)) {
        const int failure = pump();
        if (signed_on()) return true;
        /* 3 and 16: no connection yet, or too slow. The library tries again by itself. */
        if (failure && failure != 3 && failure != 16) return false;
    }
    note("not signed in after %d s", seconds);
    return false;
}

static LONG WINAPI crashed(EXCEPTION_POINTERS *what)
{
    note("the host crashed, code %08lx", what->ExceptionRecord->ExceptionCode);
    return EXCEPTION_CONTINUE_SEARCH;
}

int main()
{
    DeleteFileA(LOG);
    SetUnhandledExceptionFilter(crashed);
    if (!read_plan()) return 1;
    tell("starting");
    note("host started");
    Secret secret;
    const bool opened = open_secret(secret);

    /* The library is not to take itself for part of the game. */
    static const char *const GAMES[] = {"SteamAppId", "SteamGameId"};
    char kept[2][32] = {};
    for (int i = 0; i < 2; i++) {
        if (GetEnvironmentVariableA(GAMES[i], kept[i], sizeof(kept[i])) >= sizeof(kept[i])) kept[i][0] = 0;
        SetEnvironmentVariableA(GAMES[i], nullptr);
    }

    HMODULE library = nullptr;
    bool signed_in = false;
    if (opened) signed_in = sign_in(secret, planned(L"client="), library);
    else note("no sign-in came from the app");
    /* A global user that was made is kept also without a sign-on: whether a game finds Steam is asked too. */
    tell(signed_in ? "signed" : "alone");

    for (int i = 0; i < 2; i++)
        if (kept[i][0]) SetEnvironmentVariableA(GAMES[i], kept[i]);
    if (!start_game()) {
        note("the game did not start, error %lu", GetLastError());
    } else {
        note("game started");
        bool used = false;
        for (int looks = 0; game_runs(); looks++) {
            if (user) {
                pump();
                signed_on();
                if (!used && looks % 50 == 0 && looks <= 3000 && (used = game_uses_library()))
                    note("the game loaded Valve's library: it found Steam running");
            }
            Sleep(100);
        }
        note("game ended%s", user && !used ? ", Valve's library was not seen in it" : "");
    }
    if (library) close_steam(library);
    return 0;
}
