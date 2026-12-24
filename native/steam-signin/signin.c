/*
 * Encrypts the player's sign-in the way the Steam client keeps it, which only a program inside
 * Windows can do. The secret comes in a variable, so that it is on no command line and in no log,
 * and leaves encrypted, as hexadecimal, in the file named by the only argument.
 */
#include <windows.h>
#include <wincrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    const char *token = getenv("GAMEDECK_STEAM_TOKEN");
    const char *account = getenv("GAMEDECK_STEAM_ACCOUNT");
    if (argc != 2 || !token || !account) return 1;

    DATA_BLOB plain = { (DWORD)strlen(token), (BYTE *)token };
    DATA_BLOB entropy = { (DWORD)strlen(account), (BYTE *)account };
    DATA_BLOB sealed;
    if (!CryptProtectData(&plain, L"BObfuscateBuffer", &entropy, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &sealed))
        return 2;

    FILE *file = fopen(argv[1], "w");
    if (!file) return 3;
    for (DWORD i = 0; i < sealed.cbData; i++) fprintf(file, "%02x", sealed.pbData[i]);
    return fclose(file) ? 3 : 0;
}
