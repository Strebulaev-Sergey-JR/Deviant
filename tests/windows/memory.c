/*
 * Holds memory the way a game does: reads in a lot, uses a small part of it all the time, and looks
 * at the rest much later. The device test sees meanwhile what it takes, and here nothing may be lost.
 */
#include "common.h"

#define ALL ((size_t)480 << 20)
#define HOT ((size_t)48 << 20)
#define WORDS(size) ((size) / sizeof(unsigned long long))

/* Nothing that could be compressed: that would be too easy. */
static unsigned long long word(size_t i)
{
    unsigned long long x = i * 0x9E3779B97F4A7C15ull + 1;
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ull;
    return x ^ x >> 27;
}

static size_t wrong(const unsigned long long *data, size_t from, size_t to)
{
    size_t i, count = 0;
    for (i = from; i < to; i++) count += data[i] != word(i);
    return count;
}

int main(void)
{
    unsigned long long *data = VirtualAlloc(NULL, ALL, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    size_t i, bad = 0;
    DWORD began, longest = 0;

    if (!data) return note("no memory"), 1;
    for (i = 0; i < WORDS(ALL); i++) data[i] = word(i);
    note("filled");
    while (GetFileAttributesA("C:\\gamedeck-go.txt") == INVALID_FILE_ATTRIBUTES) {
        began = GetTickCount();
        bad += wrong(data, 0, WORDS(HOT));
        began = GetTickCount() - began;
        if (began > longest) longest = began;
        Sleep(250);
    }
    began = GetTickCount();
    bad += wrong(data, WORDS(HOT), WORDS(ALL));
    began = GetTickCount() - began;
    /* what is given up and taken again is zeros, and holds what is written then */
    if (!VirtualFree(data, HOT, MEM_DECOMMIT) || !VirtualAlloc(data, HOT, MEM_COMMIT, PAGE_READWRITE)) return note("not taken again"), 1;
    for (i = 0; i < WORDS(HOT); i++) bad += data[i] != 0;
    for (i = 0; i < WORDS(HOT); i++) data[i] = word(i);
    bad += wrong(data, 0, WORDS(ALL));
    note("wrong %u, longest look %u ms, all of it again in %u ms", (unsigned)bad, (unsigned)longest, (unsigned)began);
    Sleep(5000);
    return 0;
}
