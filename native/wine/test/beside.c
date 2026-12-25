/* Tests server/beside.c: which programs run beside a game and which cores are the slow ones. */
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../server/beside.h"

#define check(what) do { if (!(what)) { printf("line %d: not so: %s\n", __LINE__, #what); exit(1); } } while (0)

static enum program kind(const char *path)
{
    unsigned short wide[4096];
    unsigned int i;

    for (i = 0; path[i]; i++) wide[i] = (unsigned char)path[i];
    return program_kind(wide, i);
}

static int slow(const char *expected, int count, const unsigned long *speeds)
{
    cpu_set_t set;
    int i;

    CPU_ZERO(&set);
    if (!slow_cores(speeds, count, &set)) return !strchr(expected, 's');
    for (i = 0; i < count; i++)
        if (!CPU_ISSET(i, &set) != (expected[i] != 's')) return 0;
    return 1;
}
#define SLOW(expected, ...) slow(expected, sizeof((unsigned long[]){ __VA_ARGS__ }) / sizeof(unsigned long), \
                                 (unsigned long[]){ __VA_ARGS__ })

int main(void)
{
    char path[3000];

    check(kind("\\??\\C:\\windows\\system32\\services.exe") == PROGRAM_BESIDE);
    check(kind("\\??\\C:\\Windows\\SysWOW64\\rundll32.exe") == PROGRAM_BESIDE);
    check(kind("\\??\\Z:\\data\\user\\0\\app\\files\\runtime\\lib\\wine\\aarch64-windows\\svchost.exe") == PROGRAM_BESIDE);
    check(kind("\\??\\C:\\windows\\explorer.exe") == PROGRAM_OTHER);
    check(kind("\\??\\C:\\windows\\system32\\explorer.exe") == PROGRAM_OTHER);
    check(kind("\\??\\C:\\windows\\system32\\winedevice.exe") == PROGRAM_OTHER);
    check(kind("\\??\\C:\\gamedeck-wait.exe") == PROGRAM_OTHER);
    check(kind("\\??\\C:\\Program Files (x86)\\Steam\\steam.exe") == PROGRAM_BESIDE);
    check(kind("\\??\\C:\\Program Files (x86)\\Steam\\bin\\cef\\cef.win7x64\\steamwebhelper.exe") == PROGRAM_BESIDE);
    check(kind("\\??\\C:\\Program Files (x86)\\Common Files\\Steam\\steamservice.exe") == PROGRAM_BESIDE);
    check(kind("\\??\\C:\\Program Files (x86)\\Steam\\steamapps\\common\\A Game\\game.exe") == PROGRAM_GAME);
    check(kind("\\??\\Z:\\storage\\emulated\\0\\games\\A Game\\Game.exe") == PROGRAM_GAME);
    memset(path, 'a', sizeof(path));
    strcpy(path + sizeof(path) - 10, "\\game.exe");
    check(kind(path) == PROGRAM_GAME);

    /* Four slow and four fast; all alike; two, three and three; one, three and four; one kind too few. */
    check(SLOW("ssss----", 1804800, 1804800, 1804800, 1804800, 2419200, 2419200, 2419200, 2419200));
    check(SLOW("--------", 1024, 1024, 1024, 1024, 1024, 1024, 1024, 1024));
    check(SLOW("sssss---", 300, 300, 800, 800, 800, 1024, 1024, 1024));
    check(SLOW("-ssss---", 1024, 250, 250, 250, 250, 870, 870, 870));
    check(SLOW("--", 1024, 1024));
    check(SLOW("--ssssss", 1024, 1024, 700, 700, 700, 700, 700, 700));

    puts("all as it should be");
    return 0;
}
