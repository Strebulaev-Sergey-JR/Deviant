/*
 * Holds the memory of a Windows program to what it really uses.
 *
 * A game reads in far more than it ever looks at again. Android keeps such memory compressed at
 * best, and only once it runs short. So one quiet thread in each program tries it out: it has one
 * page of a piece of memory compressed, and looks a while later whether that came back. If it did,
 * the program needs it, and the piece is left alone for ever longer. If it did not, the rest of the
 * piece follows, and when that is not missed either, it goes to a file on the disk and takes no
 * memory at all. The kernel reads it again by itself when it is touched, so the
 * program notices nothing but the moment that takes.
 *
 * This is compiled into Wine's ntdll.so, which knows what each page is and has the lock for it. The
 * test beside it stands in for Wine.
 */
#ifndef KEEPER_TEST
#if 0
#pragma makedep unix
#endif
#include "config.h"
#endif

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include "keeper.h"

#ifndef MADV_PAGEOUT
#define MADV_PAGEOUT 21
#endif
#ifndef MADV_DODUMP
#define MADV_DODUMP 17
#endif
#ifndef FALLOC_FL_PUNCH_HOLE
#define FALLOC_FL_KEEP_SIZE 1
#define FALLOC_FL_PUNCH_HOLE 2
#endif

#define PAGE        4096u
#define PIECE       65536u               /* what is tried and moved at once */
#define PAGES       (PIECE / PAGE)
#define REGION_BITS 30
#define REGION      ((uintptr_t)1 << REGION_BITS)
#define IN_REGION   (REGION / PIECE)
#define REGIONS     512
#define BATCH       64u                  /* pieces written before the disk is waited for */
#define PRESENT     ((uint64_t)1 << 63)
#define SWAPPED     ((uint64_t)1 << 62)
#define OF_A_FILE   ((uint64_t)1 << 61)
#define FIRST_WRITE ((int64_t)2 << 30)   /* what one program may write to the disk at first */
#define HOUR_WRITE  ((int64_t)1 << 30)   /* and each hour after that: disks wear out */
#define SMALL       65536u               /* pages: one that takes less may be put away whole */
#define KEEP_FREE   ((uint64_t)2 << 30)  /* room on the disk that is never taken */
#define COLD_ROOM   16384u               /* pieces for the disk in one go */
#define MOST_AREAS  40000                /* the kernel allows a process 65530 */

enum { FRESH, USED, TRIED, PROBED };     /* what is known of a piece */
#define KIND   0x03
#define MOVED  0x04                      /* its place in the file holds something */
#define SEEN   0x08                      /* and is still mapped */
#define EVER   0x10                      /* it was moved, or is just being moved */
#define STAYS  0x20                      /* it is not for the disk, as long as nobody touches it */
#define LOST   0x40                      /* it was not there when last looked for */

struct piece
{
    uint8_t  state;
    uint8_t  level : 4;                  /* how often it came back */
    uint8_t  probe : 4;                  /* the page of it that was tried first */
    uint16_t round;                      /* when it was tried, or is to be tried */
};

struct region
{
    uintptr_t     start;
    struct piece *pieces;
    uint32_t    (*sums)[PAGES];          /* of the pages in the file */
};

struct area
{
    uintptr_t start, end;
    int       ours;                      /* 1: of our file, 2: and nobody may read it just now */
};

static struct region regions[REGIONS];
static volatile int region_count;
static struct area *areas;
static size_t area_count, area_room;
static int all_areas;                    /* whether none is missing */
static uintptr_t *cold;
static size_t cold_count;
static char *copies;                     /* BATCH pieces */
static uint64_t pagemap[512];
static char text[65536];
static int file = -1, pagemap_fd = -1, reclaim_fd = -1;
static ino_t file_inode;
static int64_t may_write;                /* bytes this program may still write */
static uint64_t wrote;
static int pace = 5000;                  /* a round, in milliseconds */
static unsigned int now;                 /* the round */
static unsigned int rests;               /* how often all was put away at once */
static volatile int *asked_to_rest;      /* counted up by native/rest, on a signal from the app */
static int rest_seen;
static unsigned int most_level = 6;      /* how rarely a piece in use is tried again */
static char state_name[512];

/* The compiler must not make calls of these: nothing here may use the program's heap. */
static int differs( const void *a, const void *b, size_t size ) { return memcmp( a, b, size ); }

static int is_zero( const char *data, size_t size )
{
    const uint64_t *word = (const uint64_t *)data, *end = (const uint64_t *)(data + size);

    for (; word < end; word += 4) if (word[0] | word[1] | word[2] | word[3]) return 0;
    return 1;
}

static void rest( unsigned int ms )
{
    struct timespec time = { ms / 1000, (long)(ms % 1000) * 1000000 };

    while (nanosleep( &time, &time ) && errno == EINTR) {}
}

/* Waits, but not when the app asks for all of the memory. */
static int rest_unless_asked( unsigned int ms )
{
    for (; ms >= 250; ms -= 250)
    {
        if (asked_to_rest && *asked_to_rest != rest_seen) return 1;
        rest( 250 );
    }
    rest( ms );
    return asked_to_rest && *asked_to_rest != rest_seen;
}

static void *room( size_t size )
{
    void *ptr = mmap( NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0 );
    return ptr == MAP_FAILED ? NULL : ptr;
}

/* Where in the file the pieces of a region are: neighbours in memory are neighbours there, so the
 * kernel makes one mapping of them. The file has holes for the rest. */
static struct region *find_region( uintptr_t addr, int make )
{
    uintptr_t start = addr & ~(REGION - 1);
    int i, count = region_count;

    for (i = 0; i < count; i++) if (regions[i].start == start) return &regions[i];
    if (!make || count == REGIONS) return NULL;
    if (!regions[count].pieces && !(regions[count].pieces = room( IN_REGION * sizeof(struct piece) ))) return NULL;
    if (!regions[count].sums && !(regions[count].sums = room( IN_REGION * sizeof(*regions->sums) ))) return NULL;
    regions[count].start = start;
    __atomic_store_n( &region_count, count + 1, __ATOMIC_RELEASE );
    return &regions[count];
}

static struct piece *find_piece( uintptr_t addr, int make )
{
    struct region *region = find_region( addr, make );
    return region ? &region->pieces[(addr - region->start) / PIECE] : NULL;
}

static off_t place_of( uintptr_t addr )
{
    struct region *region = find_region( addr, 0 );
    return ((off_t)(region - regions) << REGION_BITS) + (off_t)(addr - region->start);
}

int keeper_moves( const void *addr )
{
    struct piece *piece = file == -1 ? NULL : find_piece( (uintptr_t)addr, 0 );
    return piece && (__atomic_load_n( &piece->state, __ATOMIC_ACQUIRE ) & EVER);
}

/* Has memory compressed. Kernels before 5.4 cannot be asked with madvise(), but those of many
 * phones have a file for it. */
static int way;                          /* 0: madvise, 1: the file, -1: there is none */

static int put_out( uintptr_t addr, size_t size )
{
    int count;
    char line[64];

    if (way == 0) return !madvise( (void *)addr, size, MADV_PAGEOUT );
    if (way == -1) return 0;
    count = snprintf( line, sizeof(line), "%llu %llu", (unsigned long long)addr, (unsigned long long)size );
    return write( reclaim_fd, line, count ) == count;
}

/* Tried on memory of our own: of the program's, some may be locked and give the same error. */
static void find_way(void)
{
    char *page = mmap( NULL, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0 );

    if (page == MAP_FAILED) return;
    *page = 1;
    if (madvise( page, PAGE, MADV_PAGEOUT ) && errno == EINVAL)
        way = (reclaim_fd = open( "/proc/self/reclaim", O_WRONLY | O_CLOEXEC )) == -1 ? -1 : 1;
    munmap( page, PAGE );
}

static const char *number( const char *at, uintptr_t *value, unsigned int base )
{
    for (*value = 0;; at++)
    {
        unsigned int digit = *at >= '0' && *at <= '9' ? *at - '0' : *at >= 'a' && *at <= 'f' ? *at - 'a' + 10 : 99;
        if (digit >= base) return at;
        *value = *value * base + digit;
    }
}

/* start-end rwxp offset device inode path */
static void take_line( const char *line )
{
    uintptr_t start, end, inode;
    const char *path;
    int ours, i, readable;

    line = number( line, &start, 16 );
    if (*line++ != '-') return;
    line = number( line, &end, 16 );
    if (*line++ != ' ' || line[3] != 'p') return;
    readable = line[0] == 'r';
    for (i = 0; i < 3; i++)
    {
        while (*line && *line != ' ') line++;
        while (*line == ' ') line++;
    }
    path = number( line, &inode, 10 );
    while (*path == ' ') path++;
    ours = inode && (ino_t)inode == file_inode && strstr( path, "keep-" );
    /* the program's own memory, by whatever name, but not the kernel's */
    if (!ours && (!readable || inode || (*path && strncmp( path, "[anon", 5 )))) return;
    if (area_count == area_room)
    {
        all_areas = 0;
        return;
    }
    areas[area_count].start = start;
    areas[area_count].end = end;
    areas[area_count++].ours = ours ? readable ? 1 : 2 : 0;
}

static size_t read_areas(void)
{
    static char line[1024];
    size_t length = 0, lines = 0;
    ssize_t count, i;
    int fd = open( "/proc/self/maps", O_RDONLY | O_CLOEXEC );

    area_count = 0;
    all_areas = fd != -1;
    if (fd == -1) return MOST_AREAS;
    while ((count = read( fd, text, sizeof(text) )) > 0)
    {
        for (i = 0; i < count; i++)
        {
            if (text[i] != '\n')
            {
                if (length < sizeof(line) - 1) line[length++] = text[i];
                continue;
            }
            line[length] = 0;
            take_line( line );
            length = 0;
            lines++;
        }
    }
    if (count < 0) all_areas = 0;
    close( fd );
    return lines;
}

/* How often a page was not in memory and had to be brought back. */
static uint64_t come_back(void)
{
    char *at;
    uintptr_t value = 0;
    int i, fd = open( "/proc/self/stat", O_RDONLY | O_CLOEXEC );
    ssize_t count = fd == -1 ? 0 : read( fd, text, 1023 );

    if (fd != -1) close( fd );
    text[count > 0 ? count : 0] = 0;
    if (!(at = strrchr( text, ')' ))) return 0;
    for (i = 0; i < 10 && at; i++) at = strchr( at + 1, ' ' );
    if (at) number( at + 1, &value, 10 );
    return value;
}

/* Whether the phone is short of memory, for whatever reason. */
static int is_short(void)
{
    uintptr_t total = 0, available = 0;
    int fd = open( "/proc/meminfo", O_RDONLY | O_CLOEXEC );
    ssize_t count = fd == -1 ? 0 : read( fd, text, 1023 );
    char *at;

    if (fd != -1) close( fd );
    text[count > 0 ? count : 0] = 0;
    if ((at = strstr( text, "MemTotal:" ))) number( at + strspn( at, "MemTotal: " ), &total, 10 );
    if ((at = strstr( text, "MemAvailable:" ))) number( at + strspn( at, "MemAvailable: " ), &available, 10 );
    return available && available < total / 6;
}

static int write_whole( const char *data, size_t size, off_t place )
{
    while (size)
    {
        ssize_t done = pwrite( file, data, size, place );
        if (done == -1 && errno == EINTR) continue;
        if (done <= 0) return 0;
        data += done;
        size -= done;
        place += done;
    }
    return 1;
}

/* It may be gone by now. Then this fails, where looking at it would end the program. */
static int take_copy( char *copy, uintptr_t addr )
{
    struct iovec to = { copy, PIECE }, from = { (void *)addr, PIECE };

    return process_vm_readv( getpid(), &to, 1, &from, 1, 0 ) == PIECE;
}

/* Puts the file, or nothing where there were only zeros, in the place of a piece of memory. While
 * the lock is held a thread that writes there waits for it in Wine's handler of faults. */
static int replace( uintptr_t addr, const char *copy, int zero )
{
    int prot, done = 0;
    void *at = (void *)addr;

    if (!keeper_hold( at, PIECE, &prot )) return 0;
    /* memory of a device cannot be told apart by its pages, but it does not take this */
    if (!madvise( at, PIECE, MADV_DODUMP ) && (!(prot & PROT_WRITE) || !mprotect( at, PIECE, prot & ~PROT_WRITE )))
    {
        if (!differs( at, copy, PIECE ))
        {
            int flags = MAP_PRIVATE | MAP_FIXED | MAP_NORESERVE | (zero ? MAP_ANONYMOUS : 0);
            done = mmap( at, PIECE, prot, flags, zero ? -1 : file, zero ? 0 : place_of( addr )) != MAP_FAILED;
        }
        if (!done && prot & PROT_WRITE) mprotect( at, PIECE, prot );
    }
    keeper_let_go();
    return done;
}

static int has_room( uint64_t size )
{
    struct statvfs disk;

    return !fstatvfs( file, &disk ) && (uint64_t)disk.f_bavail * disk.f_frsize > KEEP_FREE + size;
}

static uint32_t sum_of( const char *page )
{
    const uint64_t *word = (const uint64_t *)page;
    uint64_t sum = 0x9E3779B97F4A7C15ull;
    unsigned int i;

    for (i = 0; i < PAGE / 8; i++) sum = (sum ^ word[i]) * 0xBF58476D1CE4E5B9ull, sum ^= sum >> 32;
    return sum;
}

/* Writes a piece to its place, but not the pages that are there already. A page that still belongs
 * to the file after it was copied was not altered before that. The sum is for the case that something
 * else has taken the place of the piece in the meantime. */
static int write_piece( uintptr_t addr, const char *copy, int known, int *written )
{
    struct region *region = find_region( addr, 0 );
    uint32_t *sums = region->sums[(addr - region->start) / PIECE];
    uint64_t pages[PAGES];
    unsigned int i, from;

    if (known && pread( pagemap_fd, pages, sizeof(pages), addr / PAGE * sizeof(*pages) ) != sizeof(pages)) known = 0;
    for (i = 0; i < PAGES;)
    {
        for (from = i; i < PAGES; i++)
        {
            uint32_t sum = sum_of( copy + i * PAGE );
            if (known && (pages[i] & (PRESENT | OF_A_FILE)) == (PRESENT | OF_A_FILE) && sums[i] == sum) break;
            sums[i] = sum;
        }
        if (i > from)
        {
            if (!write_whole( copy + from * PAGE, (i - from) * PAGE, place_of( addr ) + from * PAGE )) return 0;
            may_write -= (i - from) * PAGE;
            wrote += (i - from) * PAGE;
            *written = 1;
        }
        if (i < PAGES) i++;
    }
    return 1;
}

static void move( const uintptr_t *addrs, unsigned int count )
{
    unsigned int i;
    int written = 0;
    char zero[BATCH], good[BATCH];

    for (i = 0; i < count; i++)
    {
        char *copy = copies + i * PIECE;
        int prot, state;

        good[i] = zero[i] = 0;
        if (!keeper_hold( (void *)addrs[i], PIECE, &prot ))
        {
            find_piece( addrs[i], 1 )->state |= STAYS;
            continue;
        }
        keeper_let_go();
        if (!take_copy( copy, addrs[i] )) continue;
        if ((zero[i] = good[i] = is_zero( copy, PIECE ))) continue;
        state = find_piece( addrs[i], 1 )->state;
        good[i] = write_piece( addrs[i], copy, (state & (MOVED | LOST)) == MOVED, &written );
    }
    /* what did not get there must not be relied on */
    if (written && fdatasync( file )) return;
    setpriority( PRIO_PROCESS, 0, 0 );
    for (i = 0; i < count; i++)
    {
        struct piece *piece = find_piece( addrs[i], 0 );

        if (!good[i]) continue;
        __atomic_or_fetch( &piece->state, EVER, __ATOMIC_ACQ_REL );
        if (!replace( addrs[i], copies + i * PIECE, zero[i] )) piece->level++;
        else if (!zero[i]) __atomic_or_fetch( &piece->state, MOVED | SEEN, __ATOMIC_ACQ_REL );
    }
    setpriority( PRIO_PROCESS, 0, 15 );
    for (i = 0; written && i < count; i++)
        if (good[i] && !zero[i]) posix_fadvise( file, place_of( addrs[i] ), PIECE, POSIX_FADV_DONTNEED );
    madvise( copies, BATCH * PIECE, MADV_DONTNEED );
}

/* Room of what the program has given back since. It has to be gone twice in a row, and never on the
 * word of a list that was not whole: what is taken for given back is lost. */
static size_t give_back(void)
{
    size_t kept = 0;
    int i, k;

    for (i = 0; i < region_count; i++)
    {
        for (k = 0; k < (int)IN_REGION; k++)
        {
            struct piece *piece = &regions[i].pieces[k];

            if (!(piece->state & MOVED)) continue;
            if (piece->state & SEEN || !all_areas || !(piece->state & LOST))
            {
                kept++;
                if (piece->state & SEEN) __atomic_and_fetch( &piece->state, (uint8_t)~LOST, __ATOMIC_ACQ_REL );
                else if (all_areas) __atomic_or_fetch( &piece->state, LOST, __ATOMIC_ACQ_REL );
            }
            else
            {
                fallocate( file, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE,
                           ((off_t)i << REGION_BITS) + (off_t)k * PIECE, PIECE );
                __atomic_and_fetch( &piece->state, (uint8_t)~(MOVED | LOST), __ATOMIC_ACQ_REL );
                piece->level = 0;
            }
            __atomic_and_fetch( &piece->state, (uint8_t)~SEEN, __ATOMIC_ACQ_REL );
        }
    }
    return kept;
}

static unsigned int due( unsigned int wait, unsigned int level )
{
    return now + (wait << (level < most_level ? level : most_level));
}

static int is_due( unsigned int round ) { return (int16_t)(now - round) >= 0; }

struct round_counts { size_t held, compressed, tried, back; };

/* Looks at every piece of one area. What is to be compressed is asked for in stretches. Without a
 * wait everything goes, whether it is in use or not. */
static void look( const struct area *area, struct round_counts *counts, size_t *budget, unsigned int wait )
{
    uintptr_t addr = (area->start + PIECE - 1) & ~(uintptr_t)(PIECE - 1), end = area->end & ~(uintptr_t)(PIECE - 1);
    uintptr_t from = 0, to = 0;
    static unsigned int probes;

    if (area->ours)
    {
        /* any page of a piece that is still there counts */
        uintptr_t part = area->start & ~(uintptr_t)(PIECE - 1);
        struct piece *piece;

        for (; part < area->end; part += PIECE)
            if ((piece = find_piece( part, 0 ))) __atomic_or_fetch( &piece->state, SEEN, __ATOMIC_ACQ_REL );
        if (area->ours == 2) return;
    }
    while (addr < end)
    {
        size_t count = (end - addr) / PAGE, i, k;

        if (count > sizeof(pagemap) / sizeof(*pagemap)) count = sizeof(pagemap) / sizeof(*pagemap);
        if (pread( pagemap_fd, pagemap, count * sizeof(*pagemap), addr / PAGE * sizeof(*pagemap) ) !=
            (ssize_t)(count * sizeof(*pagemap))) return;
        for (i = 0; i < count; i += PAGES, addr += PIECE)
        {
            unsigned int present = 0, swapped = 0;
            struct piece *piece;

            for (k = i; k < i + PAGES; k++)
            {
                present += !!(pagemap[k] & PRESENT);
                swapped += !!(pagemap[k] & SWAPPED);
            }
            if (!present && !swapped) continue;
            counts->held += present;
            counts->compressed += swapped;
            if (!(piece = find_piece( addr, 1 ))) continue;
            if (!present)
            {
                if ((piece->state & KIND) != TRIED)
                {
                    piece->state = (piece->state & ~KIND) | TRIED;
                    piece->round = now;
                }
                else if (!(piece->state & STAYS) && (uint16_t)(now - piece->round) >= wait && cold_count < COLD_ROOM)
                    cold[cold_count++] = addr;
                continue;
            }
            if (wait && (piece->state & KIND) == TRIED)
            {
                counts->back += present;
                if (piece->level < 15) piece->level++;
                piece->state = (piece->state & ~(KIND | STAYS)) | USED;
                piece->round = due( wait, piece->level );
                continue;
            }
            if (wait && (piece->state & KIND) == FRESH)
            {
                piece->state |= USED;
                piece->round = due( wait, 0 );
                continue;
            }
            if (wait && (piece->state & KIND) == USED)
            {
                /* One page tells nearly as much as all of them, and costs next to nothing if the
                 * program wants it back: a game may be using this in every picture. */
                if (!is_due( piece->round ) || !*budget) continue;
                k = (addr / PIECE * 7 + now) % PAGES;
                while (!(pagemap[i + k] & PRESENT)) k = (k + 1) % PAGES;
                if (!put_out( addr + k * PAGE, PAGE )) continue;
                --*budget;
                counts->tried++;
                piece->probe = k;
                piece->state = (piece->state & ~KIND) | PROBED;
                piece->round = now;
                /* what comes back shall not all come back at the same moment */
                if (!(++probes % 32)) rest( 10 );
                continue;
            }
            if (wait)
            {
                if ((uint16_t)(now - piece->round) < 2) continue;
                if (pagemap[i + piece->probe] & PRESENT)
                {
                    counts->back++;
                    if (piece->level < 15) piece->level++;
                    piece->state = (piece->state & ~(KIND | STAYS)) | USED;
                    piece->round = due( wait, piece->level );
                    continue;
                }
            }
            if (*budget < present) continue;
            *budget -= present;
            counts->tried += present;
            piece->state = (piece->state & ~KIND) | TRIED;
            piece->round = now;
            if (to == addr && to - from < 4 * PIECE) to += PIECE;
            else
            {
                if (from < to) { put_out( from, to - from ); rest( 1 ); }
                from = addr;
                to = addr + PIECE;
            }
        }
    }
    if (from < to) put_out( from, to - from );
}

/* All there is, for a program that is about to be stopped or that nobody sees. */
static void put_all_away(void)
{
    struct round_counts counts = { 0, 0, 0, 0 };
    size_t i, budget;
    int step, all = is_short();  /* and a small one is back soon */

    /* what is asked for in the first step is gone in the second */
    for (step = 0; step < 2; step++)
    {
        read_areas();
        cold_count = 0;
        for (i = 0; i < area_count; i++)
        {
            budget = ~(size_t)0;
            look( &areas[i], &counts, &budget, 0 );
        }
        give_back();
        if (!step && counts.held + counts.compressed < SMALL) all = 1;
    }
    if (has_room( cold_count * PIECE ))
    {
        size_t kept = 0;

        /* what it uses all the time stays compressed while there is room, not to wear out the disk */
        for (i = 0; i < cold_count; i++) if (all || !find_piece( cold[i], 1 )->level) cold[kept++] = cold[i];
        for (i = 0; i < kept && may_write > BATCH * PIECE; i += BATCH)
            move( cold + i, kept - i < BATCH ? kept - i : BATCH );
    }
}

/* What the app shows of each program. */
static void tell( const struct round_counts *counts, size_t kept )
{
    int fd, count = snprintf( text, 256, "held %zu compressed %zu disk %zu left %lld rests %u way %d wrote %llu\n", counts->held * 4,
                              counts->compressed * 4, kept * 64, (long long)(may_write >> 10), rests, way, (unsigned long long)(wrote >> 10) );

    if ((fd = open( state_name, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600 )) == -1) return;
    if (write( fd, text, count ) == count && ftruncate( fd, count )) {}
    close( fd );
}

static void *keep( void *arg )
{
    size_t budget = 4096, most = 0, held = 0, i;
    unsigned int times = 1;
    uint64_t faults;
    int idle = 0, asked;
    static const struct round_counts nothing;

    setpriority( PRIO_PROCESS, 0, 15 );
    /* the app sees from now on that there is somebody to ask */
    tell( &nothing, 0 );
    asked = rest_unless_asked( pace * 3 );
    for (faults = come_back();; asked = rest_unless_asked( pace * times ))
    {
        struct round_counts counts = { 0, 0, 0, 0 };
        size_t lines, left, all, kept, given;
        uint64_t before = faults;
        unsigned int wait;

        now++;
        if (asked)
        {
            rest_seen = *asked_to_rest;
            put_all_away();
            rests++;
            asked = 0;
        }
        lines = read_areas();
        faults = come_back();
        /* the program is busy bringing things back: that is what stutters */
        if (faults - before > (uint64_t)pace * 3) budget = budget / 4;
        if (budget < 1024) budget = 1024;
        /* how many rounds a piece must not be missed before it goes to the disk */
        wait = is_short() ? 3 : 6;
        if (may_write < FIRST_WRITE) may_write += HOUR_WRITE / 3600000 * pace * times;
        /* the aim is a quarter of what it once took: above that it is tried harder */
        most_level = held * 4 > most ? 4 : 6;
        left = given = budget;
        cold_count = 0;
        for (i = 0; i < area_count; i++) look( &areas[i], &counts, &left, wait );
        kept = give_back();
        all = counts.held + counts.compressed + kept * PAGES;
        if (all > most) most = all;
        held = counts.held;

        if (lines < MOST_AREAS && has_room( cold_count * PIECE ))
        {
            /* not all at once: the disk is the game's too */
            for (i = 0; i < cold_count && i < 1024 && may_write > BATCH * PIECE; i += BATCH)
            {
                move( cold + i, cold_count - i < BATCH ? cold_count - i : BATCH );
                rest( 20 );
            }
        }
        tell( &counts, kept );
        /* a small one is looked after less often, and so is one that has long settled */
        times = all < 4096 ? 4 : counts.tried || cold_count || counts.held * 4 > most ? 1 : 2;

        /* tried in vain: the program is using most of it, so there is no hurry */
        if (counts.back * 2 > given && budget > 2048) budget /= 2;
        else if (counts.back * 8 < given && budget < 65536) budget *= 2;
        /* no way to have memory compressed on this phone */
        if (now > 8 && counts.held > 4096 && !counts.compressed && !kept && ++idle > 40)
        {
            /* the app shall not wait for this one */
            unlink( state_name );
            return NULL;
        }
    }
    return arg;
}

void keeper_start(void)
{
    const char *folder = getenv( "GAMEDECK_KEEP" ), *value;
    char name[512];
    sigset_t all, old;
    pthread_attr_t attr;
    pthread_t thread;
    struct stat st;

    if (!folder || !*folder || file != -1 || sysconf( _SC_PAGESIZE ) != PAGE) return;
    if ((value = getenv( "GAMEDECK_KEEP_PACE" )) && atoi( value ) > 0) pace = atoi( value );
    may_write = FIRST_WRITE;
    if ((value = getenv( "GAMEDECK_KEEP_MOST" )) && atoll( value ) > 0) may_write = atoll( value ) << 20;

    snprintf( name, sizeof(name), "%s/keep-%u", folder, (unsigned int)getpid() );
    snprintf( state_name, sizeof(state_name), "%s/state-%u", folder, (unsigned int)getpid() );
    unlink( name );
    if ((pagemap_fd = open( "/proc/self/pagemap", O_RDONLY | O_CLOEXEC )) == -1) return;
    /* nobody else needs its name, and without one it cannot be left behind */
    if ((file = open( name, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600 )) == -1) return;
    unlink( name );
    if (fstat( file, &st )) return;
    file_inode = st.st_ino;

    area_room = 60000;
    areas = room( area_room * sizeof(*areas) );
    cold = room( COLD_ROOM * sizeof(*cold) );
    copies = room( BATCH * PIECE );
    if (!areas || !cold || !copies) return;

    find_way();
    asked_to_rest = dlsym( RTLD_DEFAULT, "gamedeck_rest_asked" );

    /* no signal of the program may end up on this thread */
    sigfillset( &all );
    pthread_sigmask( SIG_SETMASK, &all, &old );
    pthread_attr_init( &attr );
    pthread_attr_setdetachstate( &attr, PTHREAD_CREATE_DETACHED );
    pthread_attr_setstacksize( &attr, 256 * 1024 );
    pthread_create( &thread, &attr, keep, NULL );
    pthread_attr_destroy( &attr );
    pthread_sigmask( SIG_SETMASK, &old, NULL );
}


/*
 * Code of x86 programs, laid out so that it can be mapped.
 *
 * The files of programs are not, so each process would read its own copy into memory that only it
 * has. Kept once more in a file of the app, page by page, all processes share it, and the kernel
 * drops what nobody runs and reads it again without asking. Only what is looked at gets into the
 * file, and each piece has a sum: one that the phone did not finish writing is not taken.
 */
#define HEADER_ROOM( count ) (((count) * sizeof(uint64_t) + PAGE - 1) & ~(size_t)(PAGE - 1))

static uint64_t sum_of( const void *data, size_t size )
{
    const uint64_t *word = data, *end = (const uint64_t *)((const char *)data + size / 8 * 8);
    uint64_t sum = size * 0x9E3779B97F4A7C15ull;

    for (; word < end; word++)
    {
        sum = (sum ^ *word) * 0xD6E8FEB86659FD93ull;
        sum ^= sum >> 32;
    }
    return sum ? sum : 1;
}

struct kept_code
{
    int       fd;
    size_t    count;
    uint64_t *sums;
};

struct kept_code *kept_code_open( int source, int64_t offset, size_t size )
{
    const char *folder = getenv( "GAMEDECK_KEEP_CODE" );
    size_t count = (size + PIECE - 1) / PIECE, all = HEADER_ROOM( count ) + ((size + PAGE - 1) & ~(size_t)(PAGE - 1));
    struct kept_code *code;
    struct stat st, there;
    char name[512];

    if (!folder || !*folder || fstat( source, &st ) || sysconf( _SC_PAGESIZE ) != PAGE) return NULL;
    if (!(code = malloc( sizeof(*code) ))) return NULL;
    snprintf( name, sizeof(name), "%s/%llx-%llx-%llx.%lx-%llx-%zx", folder, (unsigned long long)st.st_dev,
              (unsigned long long)st.st_ino, (unsigned long long)st.st_ctim.tv_sec, (long)st.st_ctim.tv_nsec,
              (unsigned long long)offset, size );
    code->count = count;
    if ((code->fd = open( name, O_RDWR | O_CREAT | O_CLOEXEC, 0600 )) != -1)
    {
        /* the app removes those that were not used for longest */
        futimens( code->fd, NULL );
        if (!fstat( code->fd, &there ) && (there.st_size == (off_t)all || !ftruncate( code->fd, all )))
        {
            code->sums = mmap( NULL, HEADER_ROOM( count ), PROT_READ | PROT_WRITE, MAP_SHARED, code->fd, 0 );
            if (code->sums != MAP_FAILED) return code;
        }
        close( code->fd );
    }
    free( code );
    return NULL;
}

void kept_code_close( struct kept_code *code )
{
    if (!code) return;
    munmap( code->sums, HEADER_ROOM( code->count ));
    close( code->fd );
    free( code );
}

void *kept_code_map( struct kept_code *code, size_t index, size_t size )
{
    uint64_t sum = __atomic_load_n( &code->sums[index], __ATOMIC_ACQUIRE );
    void *data;

    if (!sum) return NULL;
    data = mmap( NULL, size, PROT_READ, MAP_PRIVATE, code->fd, HEADER_ROOM( code->count ) + index * PIECE );
    if (data == MAP_FAILED) return NULL;
    if (sum_of( data, size ) == sum) return data;
    munmap( data, size );
    return NULL;
}

int kept_code_put( struct kept_code *code, size_t index, const void *data, size_t size )
{
    struct statvfs disk;
    size_t done = 0;

    if (fstatvfs( code->fd, &disk ) || (uint64_t)disk.f_bavail * disk.f_frsize < KEEP_FREE / 2) return 0;
    while (done < size)
    {
        ssize_t count = pwrite( code->fd, (const char *)data + done, size - done,
                                HEADER_ROOM( code->count ) + index * PIECE + done );
        if (count == -1 && errno == EINTR) continue;
        if (count <= 0) return 0;
        done += count;
    }
    __atomic_store_n( &code->sums[index], sum_of( data, size ), __ATOMIC_RELEASE );
    return 1;
}
