/*
 * What runs beside a game.
 *
 * Steam with its web pages and the services of Windows have little to do while a game runs, but
 * Android gives a thread that has just woken any core that is idle, and that is one of the fast ones
 * whenever a thread of the game waits for a moment. The game's thread then comes back to a slow core,
 * or to one whose caches are full of something else. So as long as a game runs, they have the slow
 * cores to themselves and give way there too. Before and after it nothing holds them back: Steam
 * starts as fast as the phone can.
 */

#ifndef BESIDE_TEST
#include "config.h"
#endif

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "beside.h"

enum { MOST_CORES = 64, LONGEST_PATH = 1024 };

static int ends_with( const char *path, const char *end )
{
    const size_t length = strlen( path ), end_length = strlen( end );
    return length >= end_length && !strcmp( path + length - end_length, end );
}

enum program program_kind( const unsigned short *path, unsigned int length )
{
    char name[LONGEST_PATH];
    unsigned int i, start = 0;

    /* Of a longer path the end is enough: it can only be a game's. */
    if (length >= LONGEST_PATH) start = length - LONGEST_PATH + 1;
    for (i = start; i < length; i++)
    {
        const unsigned short c = path[i];
        name[i - start] = c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c == '/' ? '\\' : c < 128 ? c : '?';
    }
    name[length - start] = 0;

    if (strstr( name, "\\windows\\system32\\" ) || strstr( name, "\\windows\\syswow64\\" ) ||
        strstr( name, "\\lib\\wine\\" ))
    {
        /* The first holds the desktop, and touches come through it; the second has the gamepads. */
        if (ends_with( name, "\\explorer.exe" ) || ends_with( name, "\\winedevice.exe" )) return PROGRAM_OTHER;
        return PROGRAM_BESIDE;
    }
    if (ends_with( name, "\\windows\\explorer.exe" )) return PROGRAM_OTHER;
    /* Deviant's own, which starts Steam and then the game: it is there before the game is. */
    if (ends_with( name, "\\gamedeck-wait.exe" )) return PROGRAM_OTHER;
    if (strstr( name, "\\steam\\" ) && !strstr( name, "\\steamapps\\" )) return PROGRAM_BESIDE;
    if (strstr( name, "\\common files\\steam\\" )) return PROGRAM_BESIDE;
    return PROGRAM_GAME;
}

int slow_cores( const unsigned long *speeds, int count, cpu_set_t *slow )
{
    unsigned long limit = 0;
    int i, chosen = 0;

    /* The slowest kind of core, and the next one too where that is less than a third of all. */
    do
    {
        unsigned long next = ~0ul;

        for (i = 0; i < count; i++)
            if (speeds[i] > limit && speeds[i] < next) next = speeds[i];
        if (next == ~0ul) return 0;
        limit = next;
        CPU_ZERO( slow );
        for (i = chosen = 0; i < count; i++)
            if (speeds[i] <= limit)
            {
                CPU_SET( i, slow );
                chosen++;
            }
    } while (chosen * 3 < count);

    return chosen < count ? chosen : 0;
}

static unsigned long read_number( const char *format, int core )
{
    unsigned long number = 0;
    char path[80];
    FILE *file;

    snprintf( path, sizeof(path), format, core );
    if (!(file = fopen( path, "r" ))) return 0;
    if (fscanf( file, "%lu", &number ) != 1) number = 0;
    fclose( file );
    return number;
}

const cpu_set_t *slow_cores_here(void)
{
    static cpu_set_t slow;
    static int known;

    if (!known)
    {
        const long configured = sysconf( _SC_NPROCESSORS_CONF );
        const int count = configured > MOST_CORES ? MOST_CORES : configured;
        /* What a core does in the same time says more than its clock, but not every phone tells. */
        static const char *const sources[] = { "/sys/devices/system/cpu/cpu%d/cpu_capacity",
                                               "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq" };
        unsigned long speeds[MOST_CORES];
        unsigned int source;
        int i;

        known = -1;
        for (source = 0; source < sizeof(sources) / sizeof(sources[0]) && known < 0; source++)
        {
            for (i = 0; i < count; i++)
                if (!(speeds[i] = read_number( sources[source], i ))) break;
            if (i == count && count > 0 && slow_cores( speeds, count, &slow )) known = 1;
        }
    }
    return known > 0 ? &slow : NULL;
}
