/*
 * Lets a Windows program move its own memory out of the way while nobody is looking at the game.
 *
 * Android ends the largest app when another needs room, and a frozen game still holds everything it
 * had. Loaded into every Windows program before it starts, this answers one signal by telling the
 * kernel that all of the program's memory can go: what was changed is kept compressed, what came from
 * a file is read again. It all comes back by itself as the game touches it.
 */
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef MADV_PAGEOUT
#define MADV_PAGEOUT 21
#endif

/* Above those Android's own libraries and Wine take. The app sends the same number. */
#define SIGNAL_REST 55

/* For native/wine/keeper.c. */
extern "C" __attribute__((visibility("default"))) int gamedeck_rest_asked = 0;

namespace {

/* Not on the stack: the signal may arrive on a thread that has little of it. */
char maps[4096];
char line[512];
int busy, reclaim = -1;
/* The app says so after the phone went off with the makers' file in use, see native/wine/keeper.c. */
bool own_way;

uintptr_t hex(const char *&text)
{
    uintptr_t value = 0;
    for (;; text++) {
        if (*text >= '0' && *text <= '9') value = value * 16 + (*text - '0');
        else if (*text >= 'a' && *text <= 'f') value = value * 16 + (*text - 'a' + 10);
        else return value;
    }
}

size_t decimal(char *to, uintptr_t value)
{
    char digits[24];
    size_t count = 0;
    do digits[count++] = '0' + value % 10; while (value /= 10);
    for (size_t i = 0; i < count; i++) to[i] = digits[count - 1 - i];
    return count;
}

/* One line of the list: "start-end rwxp offset device inode path". */
size_t give_up(const char *text)
{
    uintptr_t start = hex(text);
    if (*text++ != '-') return 0;
    uintptr_t end = hex(text);
    if (*text++ != ' ' || text[0] != 'r' || text[3] != 'p') return 0;
    /* Memory of devices, the graphics chip's above all, and the kernel's own pages stay. */
    if (strstr(text, " /dev/") && !strstr(text, " /dev/ashmem")) return 0;
    if (strstr(text, "[v")) return 0;
    if (!madvise(reinterpret_cast<void *>(start), end - start, MADV_PAGEOUT)) return end - start;
    if (errno != EINVAL || reclaim < 0) return 0;
    /* Kernels before 5.4 cannot be asked like that, but those of many phones have a file for it. */
    char range[48];
    size_t at = decimal(range, start);
    range[at++] = ' ';
    at += decimal(range + at, end - start);
    return write(reclaim, range, at) == static_cast<ssize_t>(at) ? end - start : 0;
}

void rest(int)
{
    if (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) return;
    int saved = errno;
    size_t given = 0, length = 0;
    if (!own_way) reclaim = open("/proc/self/reclaim", O_WRONLY | O_CLOEXEC);
    int file = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (file >= 0) {
        ssize_t count;
        while ((count = read(file, maps, sizeof(maps))) > 0) {
            for (ssize_t i = 0; i < count; i++) {
                if (maps[i] == '\n') {
                    line[length] = 0;
                    given += give_up(line);
                    length = 0;
                } else if (length < sizeof(line) - 1) {
                    line[length++] = maps[i];
                }
            }
        }
        close(file);
    }
    if (reclaim >= 0) close(reclaim);
    /* Wine goes on from here: what is not used at all it moves to the disk. */
    __atomic_add_fetch(&gamedeck_rest_asked, 1, __ATOMIC_RELEASE);

    /* Said without the C library's printing, which a signal must not use. */
    char said[64] = "gamedeck: put to rest ";
    size_t at = strlen(said), megabytes = given >> 20;
    at += decimal(said + at, megabytes);
    memcpy(said + at, " MB\n", 4);
    if (write(2, said, at + 4) < 0) { /* nobody to tell */ }

    errno = saved;
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

__attribute__((constructor)) void listen()
{
    const char *way = getenv("GAMEDECK_KEEP_WAY");
    own_way = way && *way;

    struct sigaction action = {};
    action.sa_handler = rest;
    action.sa_flags = SA_RESTART | SA_ONSTACK;
    sigaction(SIGNAL_REST, &action, nullptr);
}

}
