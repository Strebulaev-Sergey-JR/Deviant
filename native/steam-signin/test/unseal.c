/*
 * Reads back a sign-in as the Steam client would, for the test of wait.c: the arguments are the
 * client's file, the account, and where to write what was sealed there.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    static char text[65536];
    static BYTE data[32768];
    if (argc != 4) return 1;
    FILE *file = fopen(argv[1], "rb");
    if (!file) return 2;
    fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    /* Every such text of Windows begins with the same number. */
    const char *at = strstr(text, "01000000d08c9ddf");
    DWORD size = 0;
    for (unsigned byte; at && sscanf(at + size * 2, "%2x", &byte) == 1; size++) data[size] = (BYTE)byte;
    DATA_BLOB sealed = {size, data}, entropy = {(DWORD)strlen(argv[2]), (BYTE *)argv[2]}, plain;
    if (!CryptUnprotectData(&sealed, NULL, &entropy, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain)) return 3;
    file = fopen(argv[3], "wb");
    if (!file) return 4;
    fwrite(plain.pbData, 1, plain.cbData, file);
    fprintf(file, "\n%s\n", getenv("GAMEDECK_PAD") ? "the pad is still there" : "the pad is gone");
    return fclose(file) ? 4 : 0;
}
