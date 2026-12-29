/*
 * A game at its least, for trying the host by hand: it loads Valve's library for games, untouched,
 * and writes down what that says of Steam.
 *
 *   running.exe steam_api64.dll result.txt
 */
#include <windows.h>
#include <stdio.h>

typedef unsigned char (*yes)(void);

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    FILE *out = fopen(argv[2], "w");
    HMODULE library = LoadLibraryA(argv[1]);
    if (!out || !library) return 1;
    yes running = (yes)(void *)GetProcAddress(library, "SteamAPI_IsSteamRunning");
    yes init = (yes)(void *)GetProcAddress(library, "SteamAPI_Init");
    if (!running || !init) return 1;
    fprintf(out, "running %d\n", running());
    fflush(out);
    fprintf(out, "init %d\n", init());
    fflush(out);
    /* Long enough for the host to look. */
    Sleep(8000);
    return 0;
}
