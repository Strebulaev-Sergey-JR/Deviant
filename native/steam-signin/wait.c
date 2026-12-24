/*
 * Waits until somebody is signed in to the Steam client, looking once a second. Ends with 0 then,
 * and with 1 when the seconds given as the only argument have passed. One program doing this costs
 * far less, under translation, than a script starting others again and again.
 */
#include <windows.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    int seconds = argc == 2 ? atoi(argv[1]) : 0;
    for (int i = 0; i < seconds; i++) {
        DWORD user = 0, size = sizeof(user);
        if (!RegGetValueA(HKEY_CURRENT_USER, "Software\\Valve\\Steam\\ActiveProcess", "ActiveUser",
                          RRF_RT_REG_DWORD, NULL, &user, &size) && user)
            return 0;
        Sleep(1000);
    }
    return 1;
}
