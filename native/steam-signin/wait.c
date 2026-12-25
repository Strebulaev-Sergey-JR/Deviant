/*
 * Starts the Steam client, waits until somebody is signed in to it, runs the game and closes the
 * client after it. One small program made for the phone's own processor does all of it: a script
 * would hold a command line and a console in memory for as long as the game runs.
 *
 * For a game that needs no client it only says where our own libraries are, starts the game and ends.
 *
 * Where the player has signed in to the app anew, it first hands that over to the client.
 *
 * What to do is in PLAN, a line for each: "steam=", "close=" and "program=" are command lines,
 * "folder=" is where the game runs, "logs=" where the client keeps its logs, "state=" the file that
 * tells the app how far this is, "seconds=" how long to wait for a client that says nothing,
 * "own=" and "user=" are the folder of our own libraries and who plays, "account=" and "local=" are
 * whom to sign in and the client's file for that, and every "set NAME=VALUE" is a variable for the
 * game alone. Without "steam=" only the program is run.
 *
 * A client that is bringing itself up to date gets as long as that takes: closed in the middle, it
 * would only have to begin again.
 */
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The client may say that it waits for a password before it takes the sign-in it has, and slow
 * phones need their time for that. Closing it then would be worse than waiting a little longer.
 */
#define ASKING_SECONDS 20
#define UPDATE_SECONDS 1200
/* The game starts as soon as somebody is signed in, so that is looked at more often than the logs. */
#define LOOKS_A_SECOND 5

static const char PLAN[] = "C:\\gamedeck-play.txt";
static const char SECRET[] = "C:\\gamedeck-signin.txt";
static const char SEALED[] = "GAMEDECK-SEALED";
static const char STEAM[] = "Software\\Valve\\Steam";
static const char ACTIVE[] = "Software\\Valve\\Steam\\ActiveProcess";

struct log {
    char path[MAX_PATH];
    LONGLONG at;
    char line[512];
    int length;
};

static HANDLE open_log(const struct log *log)
{
    return CreateFileA(log->path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, 0, NULL);
}

/* Only what is written from now on counts: the logs still hold what earlier clients said. */
static void begin(struct log *log, const char *folder, const char *name)
{
    LARGE_INTEGER size = {0};
    snprintf(log->path, sizeof(log->path), "%s\\%s", folder, name);
    HANDLE file = open_log(log);
    if (file != INVALID_HANDLE_VALUE) {
        GetFileSizeEx(file, &size);
        CloseHandle(file);
    }
    log->at = size.QuadPart;
}

/* Gives each new whole line to `take`. */
static void read_new(struct log *log, void (*take)(const char *line))
{
    char part[4096];
    DWORD count;
    LARGE_INTEGER size, at;
    HANDLE file = open_log(log);
    if (file == INVALID_HANDLE_VALUE) return;
    /* A log that has grown too long is begun anew. */
    if (GetFileSizeEx(file, &size) && size.QuadPart < log->at) log->at = 0;
    at.QuadPart = log->at;
    SetFilePointerEx(file, at, NULL, FILE_BEGIN);
    while (ReadFile(file, part, sizeof(part), &count, NULL) && count) {
        log->at += count;
        for (DWORD i = 0; i < count; i++) {
            if (part[i] == '\n') {
                log->line[log->length] = 0;
                take(log->line);
                log->length = 0;
            } else if (log->length < (int)sizeof(log->line) - 1) {
                log->line[log->length++] = part[i];
            }
        }
    }
    CloseHandle(file);
}

static int updating, asking, percent, started, knows_account;

static void take_update(const char *line)
{
    const char *found = strstr(line, "Downloading update (");
    if (found) {
        /* "(124,708 of 264,403 KB)" */
        long long numbers[2] = {0, 0};
        int which = 0;
        for (const char *c = found + 20; *c && *c != ')'; c++) {
            if (*c >= '0' && *c <= '9') numbers[which] = numbers[which] * 10 + (*c - '0');
            else if (*c == 'o') which = 1;
        }
        updating = 1;
        percent = numbers[1] > 0 ? (int)(numbers[0] * 100 / numbers[1]) : 0;
    } else if (strstr(line, "Extracting package") || strstr(line, "Installing update")) {
        updating = 1;
        percent = 100;
    } else if (strstr(line, "Startup - ")) {
        updating = 0;
        started = 1;
    }
}

static void take_sign_in(const char *line)
{
    const char *found = strstr(line, "SetLoginState: ");
    if (found) asking = !strncmp(found + 15, "WaitingForCredentials", 21);
}

/* While the client talks to Steam's servers it names the account: "[U:1:0]" is nobody. */
static void take_connection(const char *line)
{
    const char *found = strstr(line, "[U:1:");
    if (found && found[5] >= '1' && found[5] <= '9') knows_account = 1;
}

static void tell(const char *path, const char *text)
{
    static char last[32];
    DWORD count;
    if (!strcmp(last, text)) return;
    strcpy(last, text);
    HANDLE file = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    WriteFile(file, text, (DWORD)strlen(text), &count, NULL);
    CloseHandle(file);
}

static int signed_in(void)
{
    DWORD user = 0, size = sizeof(user);
    return !RegGetValueA(HKEY_CURRENT_USER, ACTIVE, "ActiveUser", RRF_RT_REG_DWORD, NULL, &user, &size) && user;
}

/* The whole of a file with a zero behind it, or NULL. */
static char *read_file(const char *path, DWORD *size)
{
    DWORD count = 0;
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    *size = GetFileSize(file, NULL);
    char *text = malloc(*size + 1);
    const int whole = text && ReadFile(file, text, *size, &count, NULL) && count == *size;
    CloseHandle(file);
    if (!whole) {
        free(text);
        return NULL;
    }
    text[*size] = 0;
    return text;
}

/* The plan as it was read, cut into lines that end in a zero each. */
static WCHAR *plan;

static int read_plan(void)
{
    DWORD size;
    char *text = read_file(PLAN, &size);
    if (!text) return 0;
    /* No text is longer in wide characters than in bytes. One more zero ends the last line's list. */
    plan = calloc(size + 2, sizeof(WCHAR));
    if (!plan) return 0;
    MultiByteToWideChar(CP_UTF8, 0, text, size, plan, size);
    free(text);
    for (WCHAR *c = plan; *c; c++) if (*c == '\n') *c = 0;
    return 1;
}

static WCHAR *after(WCHAR *line, const WCHAR *name)
{
    const size_t length = wcslen(name);
    return wcsncmp(line, name, length) ? NULL : line + length;
}

/* What the plan says of `name`, or an empty text. The last line is empty, and no other. */
static WCHAR *planned(const WCHAR *name)
{
    static WCHAR nothing[1];
    for (WCHAR *line = plan; *line; line += wcslen(line) + 1) {
        WCHAR *value = after(line, name);
        if (value) return value;
    }
    return nothing;
}

static HANDLE run(WCHAR *command, const WCHAR *folder)
{
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process;
    if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, 0, NULL, folder, &startup, &process)) return NULL;
    CloseHandle(process.hThread);
    return process.hProcess;
}

static void active(const char *name, DWORD value)
{
    RegSetKeyValueA(HKEY_CURRENT_USER, ACTIVE, name, REG_DWORD, &value, sizeof(value));
}

static int start_steam(void)
{
    /*
     * A client that was closed from outside leaves its last user written down, which would pass for
     * being signed in before the new one has so much as started. So would what is said for our own.
     */
    active("ActiveUser", 0);
    active("pid", 0);
    HANDLE steam = run(planned(L"steam="), NULL);
    if (steam) CloseHandle(steam);
    return steam != NULL;
}

/* For a client that nobody signed in to: it would only take memory from the game. */
static void end_steam(void)
{
    PROCESSENTRY32W entry = {sizeof(entry)};
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list == INVALID_HANDLE_VALUE) return;
    for (BOOL more = Process32FirstW(list, &entry); more; more = Process32NextW(list, &entry)) {
        if (_wcsicmp(entry.szExeFile, L"steam.exe") && _wcsicmp(entry.szExeFile, L"steamwebhelper.exe")) continue;
        HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, entry.th32ProcessID);
        if (!process) continue;
        TerminateProcess(process, 1);
        CloseHandle(process);
    }
    CloseHandle(list);
}

/* Starts what is not a program but, say, a script, the way a double click would. */
static HANDLE open_file(const WCHAR *command, const WCHAR *folder)
{
    static WCHAR file[4096];
    SHELLEXECUTEINFOW info = {sizeof(info)};
    const WCHAR *end = *command == '"' ? wcschr(command + 1, '"') : NULL;
    if (!end || end - command > 4000) return NULL;
    memcpy(file, command + 1, (size_t)(end - command - 1) * sizeof(WCHAR));
    /* Only now: it brings half of Windows with it. */
    HMODULE shell = LoadLibraryW(L"shell32.dll");
    BOOL (WINAPI *execute)(SHELLEXECUTEINFOW *) = shell ? (void *)GetProcAddress(shell, "ShellExecuteExW") : NULL;
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    info.lpFile = file;
    info.lpParameters = end + 1;
    info.lpDirectory = folder;
    info.nShow = SW_SHOWNORMAL;
    return execute && execute(&info) ? info.hProcess : NULL;
}

static HANDLE start_game(void)
{
    for (WCHAR *line = plan; *line; line += wcslen(line) + 1) {
        WCHAR *name = after(line, L"set "), *value = name ? wcschr(name, '=') : NULL;
        if (!value) continue;
        *value = 0;
        SetEnvironmentVariableW(name, value + 1);
        *value = '=';
    }
    WCHAR *command = planned(L"program="), *folder = planned(L"folder=");
    /* Some games look for their files where they are run, whatever they were told. */
    SetCurrentDirectoryW(folder);
    HANDLE game = run(command, folder);
    return game ? game : open_file(command, folder);
}

static void play(void)
{
    HANDLE game = start_game();
    if (!game) return;
    WaitForSingleObject(game, INFINITE);
    CloseHandle(game);
}

static void library(const char *name, const WCHAR *folder, const WCHAR *file)
{
    WCHAR path[MAX_PATH];
    const int length = snwprintf(path, MAX_PATH, L"%ls\\%ls", folder, file);
    WCHAR wide[32];
    MultiByteToWideChar(CP_ACP, 0, name, -1, wide, 32);
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", wide, REG_SZ, path, (DWORD)(length + 1) * sizeof(WCHAR));
}

/*
 * A game looks up which client runs, whether that program is still there and where its libraries
 * are. The one that holds the desktop is there for as long as any game is.
 */
static int play_with_own(const WCHAR *folder)
{
    DWORD desktop = 0;
    GetWindowThreadProcessId(GetDesktopWindow(), &desktop);
    library("SteamClientDll", folder, L"steamclient.dll");
    library("SteamClientDll64", folder, L"steamclient64.dll");
    active("pid", desktop ? desktop : GetCurrentProcessId());
    active("ActiveUser", (DWORD)wcstoul(planned(L"user="), NULL, 10));
    if (!desktop) {
        play();
        return 0;
    }
    HANDLE game = start_game();
    if (game) CloseHandle(game);
    return game ? 0 : 1;
}

static void narrow(const WCHAR *name, char *into, int size)
{
    WideCharToMultiByte(CP_ACP, 0, planned(name), -1, into, size, NULL, NULL);
}

static int byte_at(const char *hex)
{
    int value = 0;
    for (int n = 0; n < 2; n++) value = value * 16 + (hex[n] <= '9' ? hex[n] - '0' : hex[n] - 'a' + 10);
    return value & 0xff;
}

/* Puts the sealed sign-in into the client's file, where the app has left room for it. */
static int put_sealed(const DATA_BLOB *sealed)
{
    char path[MAX_PATH];
    DWORD size, count;
    int done = 0;
    narrow(L"local=", path, sizeof(path));
    char *text = read_file(path, &size);
    char *place = text ? strstr(text, SEALED) : NULL;
    char *hex = malloc(sealed->cbData * 2 + 1);
    if (place && hex) {
        for (DWORD i = 0; i < sealed->cbData; i++) sprintf(hex + i * 2, "%02x", sealed->pbData[i]);
        const char *rest = place + strlen(SEALED);
        HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            done = WriteFile(file, text, (DWORD)(place - text), &count, NULL) &&
                   WriteFile(file, hex, sealed->cbData * 2, &count, NULL) &&
                   WriteFile(file, rest, (DWORD)strlen(rest), &count, NULL);
            CloseHandle(file);
        }
    }
    free(hex);
    free(text);
    return done;
}

/* Encrypts the sign-in the way the client keeps it, which only a program inside Windows can do. */
static int seal(char *token, DWORD length, char *account)
{
    BOOL (WINAPI *protect)(DATA_BLOB *, LPCWSTR, DATA_BLOB *, PVOID, CRYPTPROTECT_PROMPTSTRUCT *, DWORD, DATA_BLOB *);
    /* Only for this moment: it would take memory for as long as the game runs. */
    HMODULE crypt = LoadLibraryW(L"crypt32.dll");
    if (!crypt) return 0;
    protect = (void *)GetProcAddress(crypt, "CryptProtectData");
    DATA_BLOB plain = {length, (BYTE *)token}, entropy = {(DWORD)strlen(account), (BYTE *)account}, sealed;
    int done = 0;
    if (protect && protect(&plain, L"BObfuscateBuffer", &entropy, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &sealed)) {
        done = put_sealed(&sealed);
        LocalFree(sealed.pbData);
    }
    FreeLibrary(crypt);
    return done;
}

/*
 * The sign-in lies in a file only for a moment, and nobody can read it there: what opens it is in a
 * variable that the app has made up for this one start. Neither is left to the programs started here.
 */
static void sign_in(void)
{
    char account[256];
    const DWORD remember = 1;
    DWORD size = 0;
    char *secret = read_file(SECRET, &size);
    const char *pad = getenv("GAMEDECK_PAD");
    DeleteFileA(SECRET);
    narrow(L"account=", account, sizeof(account));
    if (secret && pad && *account && strlen(pad) >= size) {
        for (DWORD i = 0; i < size / 2; i++) secret[i] = (char)(byte_at(secret + i * 2) ^ byte_at(pad + i * 2));
        if (seal(secret, size / 2, account)) {
            /* The client then signs this one in without asking. */
            RegSetKeyValueA(HKEY_CURRENT_USER, STEAM, "AutoLoginUser", REG_SZ, account, (DWORD)strlen(account) + 1);
            RegSetKeyValueA(HKEY_CURRENT_USER, STEAM, "RememberPassword", REG_DWORD, &remember, sizeof(remember));
        }
        SecureZeroMemory(secret, size);
    }
    free(secret);
    SetEnvironmentVariableA("GAMEDECK_PAD", NULL);
}

/* "signed", "asks" for a client that has nobody to sign in, "alone" for one that says nothing. */
static const char *wait_for_steam(const char *state)
{
    static struct log update, sign_in, connection;
    static char logs[MAX_PATH];
    const int seconds = _wtoi(planned(L"seconds="));
    int quiet = 0, asked = 0;
    narrow(L"logs=", logs, sizeof(logs));
    begin(&update, logs, "bootstrap_log.txt");
    begin(&sign_in, logs, "steamui_login.txt");
    begin(&connection, logs, "connection_log.txt");
    if (!start_steam()) return "alone";
    for (;;) {
        char text[32];
        started = 0;
        read_new(&update, take_update);
        read_new(&sign_in, take_sign_in);
        read_new(&connection, take_connection);
        if (started) quiet = 0;
        if (updating) snprintf(text, sizeof(text), "updating %d", percent);
        else strcpy(text, "starting");
        tell(state, text);
        asked = asking && !knows_account ? asked + 1 : 0;
        if (asked > ASKING_SECONDS) return "asks";
        if (++quiet > (updating ? UPDATE_SECONDS : seconds)) return "alone";
        for (int n = 0; n < LOOKS_A_SECOND; n++) {
            Sleep(1000 / LOOKS_A_SECOND);
            if (signed_in()) return "signed";
        }
    }
}

int main(void)
{
    static char state[MAX_PATH];
    if (!read_plan()) return 1;
    const WCHAR *own = planned(L"own=");
    if (*own) return play_with_own(own);
    sign_in();
    if (!*planned(L"steam=")) {
        play();
        return 0;
    }
    narrow(L"state=", state, sizeof(state));
    const char *found = wait_for_steam(state);
    const int signed_in_now = !strcmp(found, "signed");
    if (!signed_in_now) end_steam();
    tell(state, found);
    play();
    if (signed_in_now) {
        HANDLE closing = run(planned(L"close="), NULL);
        if (closing) CloseHandle(closing);
    }
    return 0;
}
