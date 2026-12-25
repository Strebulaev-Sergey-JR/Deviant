/*
 * Waits until somebody is signed in to the Steam client. One program doing this costs far less,
 * under translation, than a script starting others again and again.
 *
 * Usage: wait FOLDER_OF_STEAM_LOGS STATE_FILE SECONDS
 *
 * Ends with 0 when somebody is signed in, with 2 when the client has nobody to sign in and asks for
 * a password, and with 1 when it has said nothing of either for the given seconds. A client that is
 * bringing itself up to date gets as long as that takes: closed in the middle, it would only have
 * to begin again. What it is doing goes to the state file, for the app to show.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The client may say that it waits for a password before it takes the sign-in it has, and slow
 * phones need their time for that. Closing it then would be worse than waiting a little longer.
 */
#define ASKING_SECONDS 20
#define UPDATE_SECONDS 1200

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

int main(int argc, char **argv)
{
    static struct log update, sign_in, connection;
    int quiet = 0, asked = 0;
    if (argc != 4) return 1;
    const int seconds = atoi(argv[3]);
    begin(&update, argv[1], "bootstrap_log.txt");
    begin(&sign_in, argv[1], "steamui_login.txt");
    begin(&connection, argv[1], "connection_log.txt");
    for (;;) {
        DWORD user = 0, size = sizeof(user);
        char text[32];
        if (!RegGetValueA(HKEY_CURRENT_USER, "Software\\Valve\\Steam\\ActiveProcess", "ActiveUser",
                          RRF_RT_REG_DWORD, NULL, &user, &size) && user)
            return 0;
        started = 0;
        read_new(&update, take_update);
        read_new(&sign_in, take_sign_in);
        read_new(&connection, take_connection);
        if (started) quiet = 0;
        if (updating) snprintf(text, sizeof(text), "updating %d", percent);
        else strcpy(text, "starting");
        tell(argv[2], text);
        asked = asking && !knows_account ? asked + 1 : 0;
        if (asked > ASKING_SECONDS) return 2;
        if (++quiet > (updating ? UPDATE_SECONDS : seconds)) return 1;
        Sleep(1000);
    }
}
