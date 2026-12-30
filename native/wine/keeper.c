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
 * Those moments must not come many at once, or a picture is late. So how fast pages come back is
 * watched all the time, and when it is too fast only what the program never wanted back is tried.
 * The disk is written to as fast as the phone takes it: after each batch the thread stays away for
 * longer when the batch or its own waking was late, and for less when both were on time.
 * With hardly room left for compressed memory nothing can be tried out. Then what Android has mostly
 * compressed goes to the disk, and so does what has merely lain in a large stretch for a while: what
 * the program does use comes back, and is left alone for ever longer.
 *
 * How hurried all this is depends on how much memory the phone has left, and with a quarter of it
 * free nothing is tried at all. While memory is short, what a program has read in large pieces also
 * leaves the kernel's copy of the file. And when the program goes
 * on after it was stopped, what it had in memory is brought back before it asks.
 *
 * A game that loads can take memory faster than any disk takes it away, and a phone with neither free
 * memory nor room for compressed memory ends programs. Then a thread that reads or takes much waits
 * until about as much has been given up, but never for long: see pace_loading().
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
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/uio.h>
#include <sys/utsname.h>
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
#ifndef SYNC_FILE_RANGE_WRITE
#define SYNC_FILE_RANGE_WAIT_BEFORE 1
#define SYNC_FILE_RANGE_WRITE       2
#define SYNC_FILE_RANGE_WAIT_AFTER  4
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
#define FIRST_WRITE ((int64_t)4 << 30)   /* what one program may write to the disk at first */
#define HOUR_WRITE  ((int64_t)1 << 30)   /* and each hour after that: disks wear out */
#define SMALL       65536u               /* pages: one that takes less may be put away whole */
#define KEEP_FREE   ((uint64_t)2 << 30)  /* room on the disk that is never taken */
#define COLD_ROOM   16384u               /* pieces for the disk in one go */
#define IN_A_ROUND  1024u                /* and how many of them are written in a round */
#define CROWDED_IN_A_ROUND 1024u         /* when there is hardly room left: no more, only sooner. Four times
                                          * as much was followed by a phone's kernel stopping. */
#define BACKED_MOST ((uint64_t)6 << 30)  /* what of a program's memory may lie in the file from the start */
#define BACKED_SPANS 32768               /* and in how many stretches */
#define BACKED_STEP ((off_t)256 << 20) /* the file grows by so much at once */
#define PUNCHES     4096                 /* stretches given up that the thread has yet to cut out */
#define GAP_FIRST   200u                 /* milliseconds between two batches for the disk, to begin with */
#define GAP_LEAST   20u
#define GAP_MOST    2000u
#define GAP_CROWDED 200u                 /* and the longest with hardly room left: the phone ends programs */
#define LARGE       ((uintptr_t)1 << 20) /* a stretch from which memory goes without being tried */
#define MOSTLY      2u                   /* rounds more that such a piece lies there first */
#define SLOW        250                  /* a batch that took so long found the phone busy */
#define LATE        60                   /* and so did a sleep that ended this much after its time */
#define MOST_AREAS  40000                /* the kernel allows a process 65530 */
#define LARGE_TAKE  ((size_t)1 << 20)    /* memory taken from which a thread may be held back */
#define PACE_ONCE   100                  /* milliseconds that it waits at most at a time, */
#define PACE_SHARE  3000                 /* and of each */
#define PACE_WINDOW 10000                /* so many. As long without anything given up, */
#define PACE_OFF    30000                /* and nobody is held back for this long */
#define PACE_PAUSE  1000                 /* nobody asked for so long: that time is counted anew */
#define PACE_AHEAD  ((uint64_t)64 << 20) /* the most that those who wait can be owed together */
#define PACE_NAMES  8                    /* threads that the report names */

enum { FRESH, USED, TRIED, PROBED };     /* what is known of a piece */
#define KIND   0x03
#define MOVED  0x04                      /* its place in the file holds something */
#define SEEN   0x08                      /* and is still mapped */
#define EVER   0x10                      /* it was moved, or is just being moved */
#define STAYS  0x20                      /* it is not for the disk, as long as nobody touches it */
#define LOST   0x40                      /* it was not there when last looked for */
#define HERE   0x80                      /* in memory while the program ran, whatever became of it */

/* What may come back between two looks at the clock, of which there are twenty in a round: three
 * hundred pages in a second. At a fortieth of a millisecond each, no picture is late for that. */
#define SLICES    20
#define MOST_BACK 75u
#define LEAST     256u                   /* pages tried in a round, however much comes back */
#define STOPPED   2500                   /* milliseconds without a sign of life: it was not only busy */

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
static uintptr_t *cold;                  /* for the disk, those first that are the least likely to be missed */
static size_t cold_count;
static uintptr_t *later;                 /* and the others, which follow them */
static size_t later_count;
/* With hardly room left, how many pieces go in a round that are still in memory, and are left of that.
 * Fewer while much comes back. */
static unsigned int resident_most = CROWDED_IN_A_ROUND, resident_left;
static int much_back;                    /* whether so much came back in the last wait */
static uintptr_t kernel[3];              /* its version, for the report */
static char *copies;                     /* BATCH pieces */
static uint64_t pagemap[512];
static char text[65536];
static int file = -1, pagemap_fd = -1, reclaim_fd = -1;
static ino_t file_inode;
static int64_t may_write;                /* bytes this program may still write */
static uint64_t wrote;
static uint64_t read_large, read_alike;  /* bytes read from files in large pieces, and see keeper_read() */
static uint64_t busy;                    /* milliseconds spent writing to the disk */
static uint64_t spent_copying, spent_writing, spent_replacing;    /* what that is made of */
static size_t partly;                    /* pieces that were partly compressed, at the last look */
#ifdef KEEPER_TEST
extern int keeper_test_crowded;          /* a test cannot fill the machine's swap */
#endif
static int pace = 5000;                  /* a round, in milliseconds */
static unsigned int now;                 /* the round */
static unsigned int rests;               /* how often all was put away at once */
static volatile int *asked_to_rest;      /* counted up by native/rest, on a signal from the app */
static int rest_seen;
static int hurried;                      /* a test, which has no time for the pace of a phone */
/* Whether the room for compressed memory is nearly taken. A phone ends programs then, however much
 * else it has: what is here has to go to the disk, and fast. */
static int crowded;
static int has_swap;                     /* whether the phone compresses memory at all */
static int tight;                        /* whether a batch in memory at once is already much */
static unsigned int gap = GAP_FIRST;     /* between two batches, as the phone has been bearing them */
static int calm;                         /* rounds in which nothing is tried that came back before */
static int away;                         /* rounds in which HERE stays, since all was put away */
static int64_t last_sign;                /* when this thread was last seen to be alive */
static int was_stopped;                  /* and was not for long, since the last round */
static unsigned int strain;              /* the most that came back in a slice of the last round */
static unsigned int most_level = 6;      /* how rarely a piece in use is tried again */
static char state_name[512];
static int low;                          /* whether little memory is free, at the last look */
static int pressing;                     /* whether who takes much is to wait */
static uint64_t freed;                   /* bytes of memory given up */
static uint64_t owed;                    /* what of that those who wait are waiting for */
static int64_t off_until;                /* holding back was in vain until then */
static int64_t stuck_since, held_last;   /* since when nothing was given up, and the last wait */
static uint64_t stuck_at;
static uint64_t paced_ms[2], paced_times, paced_gave;
static struct { char name[16]; uint64_t ms; } paced[PACE_NAMES];
static pthread_mutex_t paced_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { char name[16]; uint64_t bytes; } took[PACE_NAMES];  /* memory taken, by thread name */
static int backing = -1;                 /* the file of memory that lies in it from the start */
static int filed;                        /* whether the app asked for that: then nothing is moved */
static off_t backing_end;                /* where the next stretch of it begins */
static uint64_t backed;                  /* bytes of it that are in use, roughly */
static struct { uintptr_t addr; size_t size; off_t place; } spans[BACKED_SPANS];
static pthread_mutex_t backing_lock = PTHREAD_MUTEX_INITIALIZER;
static off_t backing_size;               /* how long the file is */
static uint64_t disk_free;               /* bytes, at the last look */
static uint64_t on_disk;                 /* and how much of the file takes room there */
static struct { off_t from, length; } punches[PUNCHES];
static unsigned int punch_count;
static pthread_mutex_t punching = PTHREAD_MUTEX_INITIALIZER;  /* one cuts at a time, so that who returns finds it done */
static __thread int spared;              /* a thread that is never held back */
static __thread int64_t window_from, window_spent;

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

static int64_t milliseconds(void)
{
    struct timespec time;

    clock_gettime( CLOCK_MONOTONIC, &time );
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

/* Called at least every quarter of a second: whoever is not heard from for much longer was stopped,
 * whatever it was at just then. */
static void sign_of_life(void)
{
    const int64_t time = milliseconds();

    if (last_sign && time - last_sign > STOPPED) was_stopped = 1;
    last_sign = time;
}

static int weigh(void);

/* Stays away after a batch that [took] so long, and finds out from that and from how late it wakes
 * how long to stay away the next time. */
static void give_way( int64_t took )
{
    const int64_t from = milliseconds();
    const unsigned int away_for = hurried ? 1 : crowded && gap > GAP_CROWDED ? GAP_CROWDED : gap;
    unsigned int left = away_for;
    int64_t late;

    while (left)
    {
        const unsigned int part = left > 200 ? 200 : left;

        sign_of_life();
        weigh();
        rest( part );
        left -= part;
    }
    late = milliseconds() - from - away_for;
    sign_of_life();
    if (took > SLOW || late > LATE) gap = gap * 2 < GAP_MOST ? gap * 2 : GAP_MOST;
    else
    {
        /* never more of the time at the disk than away from it */
        unsigned int least = took > GAP_LEAST ? took : GAP_LEAST;
        gap -= gap / 8;
        if (gap < least) gap = least;
    }
}

/* How often a page was not in memory and had to be brought back. */
static uint64_t come_back(void)
{
    struct rusage usage;

    return getrusage( RUSAGE_SELF, &usage ) ? 0 : usage.ru_majflt;
}

enum { WAITED, ASKED, STARTED_AGAIN };

/* How much memory the phone has left, for whatever reason. */
enum { SHORT, ENOUGH, PLENTY };

static int left_of_memory(void);

/* what the last round found, which is why the wait after it is as long as it is */
static int decided_level, decided_crowded;

/* Waits for some rounds, unless the app asks for all of the memory, the program was stopped and
 * goes on now, or the phone has become shorter of memory than it was when the wait was decided on:
 * a game that loads can fill the phone while a long wait runs out. Meanwhile it is seen how much
 * comes back at once. */
static int wait_for( unsigned int rounds )
{
    const unsigned int round = crowded ? pace / 5 : pace;
    const unsigned int slice = round > SLICES ? round / SLICES : 1;
    unsigned int left = rounds * SLICES;
    uint64_t before = come_back(), after;

    for (strain = 0; left; left--, before = after)
    {
        sign_of_life();
        if (was_stopped) return STARTED_AGAIN;
        if (asked_to_rest && *asked_to_rest != rest_seen) return ASKED;
        if (weigh() < decided_level || (crowded && !decided_crowded)) break;
        rest( slice );
        after = come_back();
        if (after - before > strain) strain = after - before;
    }
    sign_of_life();
    return was_stopped ? STARTED_AGAIN : asked_to_rest && *asked_to_rest != rest_seen ? ASKED : WAITED;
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

static void stop_pacing( int64_t time )
{
    int64_t until = __atomic_load_n( &off_until, __ATOMIC_RELAXED );

    /* counted once, however many find it out at the same time */
    if (time < until || !__atomic_compare_exchange_n( &off_until, &until, time + PACE_OFF, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED )) return;
    __atomic_add_fetch( &paced_gave, 1, __ATOMIC_RELAXED );
}

/* What draws, sounds or talks to others must not wait. Windows' names for threads are Linux's too. */
static int must_not_wait( const char *name )
{
    static const char *const names[] = { "audio", "sound", "fmod", "wwise", "xaudio", "mixer", "gfx",
                                         "render", "rhi", "network", "socket" };
    char lower[16];
    unsigned int i;

    for (i = 0; i < sizeof(lower) - 1 && name[i]; i++)
        lower[i] = name[i] >= 'A' && name[i] <= 'Z' ? name[i] - 'A' + 'a' : name[i];
    lower[i] = 0;
    for (i = 0; i < sizeof(names) / sizeof(*names); i++) if (strstr( lower, names[i] )) return 1;
    return 0;
}

/* The report names who waited. Its words are parted by spaces, so a name has none. */
static void tell_of_wait( const char *name, uint64_t ms )
{
    char word[16];
    unsigned int i;

    for (i = 0; i < sizeof(word) - 1 && name[i]; i++) word[i] = (unsigned char)name[i] > ' ' ? name[i] : '_';
    word[i] = 0;
    /* Wine stops a thread wherever it is, with this lock too: nobody may wait for it. A name goes
     * untold then. */
    if (pthread_mutex_trylock( &paced_lock )) return;
    for (i = 0; i < PACE_NAMES - 1; i++) if (!paced[i].name[0] || !strcmp( paced[i].name, word )) break;
    /* the last is for all who found no room */
    strcpy( paced[i].name, i < PACE_NAMES - 1 ? word : "others" );
    paced[i].ms += ms;
    pthread_mutex_unlock( &paced_lock );
}

/* A thread has just read, or is about to take, [size] bytes. While there is hardly room for them it
 * waits here until about as much has been given up. No lock of ours or of Wine's is held, but the
 * program's own cannot all be known: so no wait is long, and no thread waits for much of the time.
 * The main thread, which in most programs has the window and draws, is never held back. */
static void pace_loading( size_t size, int taking )
{
    const int error = errno;
    char name[16] = "";
    int64_t from, spent, most;
    uint64_t have, before, target;

    if (!__atomic_load_n( &pressing, __ATOMIC_RELAXED ) || spared || gettid() == getpid()) return;
    from = milliseconds();
    if (from < __atomic_load_n( &off_until, __ATOMIC_RELAXED )) return;
    have = __atomic_load_n( &freed, __ATOMIC_RELAXED );
    /* The wait was in vain where nothing was given up through all the time that some waited. It is
     * counted anew after a pause, in which nobody asked. */
    if (have != __atomic_load_n( &stuck_at, __ATOMIC_RELAXED ) ||
        from - __atomic_load_n( &held_last, __ATOMIC_RELAXED ) > PACE_PAUSE)
        __atomic_store_n( &stuck_since, 0, __ATOMIC_RELAXED );
    else if (__atomic_load_n( &stuck_since, __ATOMIC_RELAXED ) &&
             from - __atomic_load_n( &stuck_since, __ATOMIC_RELAXED ) >= PACE_SHARE)
    {
        stop_pacing( from );
        return;
    }
    if (from - window_from >= PACE_WINDOW)
    {
        window_from = from;
        window_spent = 0;
    }
    if (window_spent >= PACE_SHARE) return;
    prctl( PR_GET_NAME, name, 0, 0, 0 );
    if (must_not_wait( name ) || !keeper_may_wait())
    {
        errno = error;
        return;
    }
    /* only who really waits starts that time */
    if (!__atomic_load_n( &stuck_since, __ATOMIC_RELAXED ))
    {
        __atomic_store_n( &stuck_at, have, __ATOMIC_RELAXED );
        __atomic_store_n( &stuck_since, from, __ATOMIC_RELAXED );
        __atomic_store_n( &held_last, from, __ATOMIC_RELAXED );
    }
    /* each waits for its own share, or many threads would pass on what was given up for one */
    before = __atomic_load_n( &owed, __ATOMIC_RELAXED );
    do
    {
        target = before < have ? have : before > have + PACE_AHEAD ? have + PACE_AHEAD : before;
        target += size;
    }
    while (!__atomic_compare_exchange_n( &owed, &before, target, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED ));

    most = PACE_SHARE - window_spent < PACE_ONCE ? PACE_SHARE - window_spent : PACE_ONCE;
    do
    {
        rest( 5 );
        spent = milliseconds() - from;
    }
    while (spent < most && __atomic_load_n( &freed, __ATOMIC_RELAXED ) < target &&
           __atomic_load_n( &pressing, __ATOMIC_RELAXED ));

    window_spent += spent;
    __atomic_store_n( &held_last, from + spent, __ATOMIC_RELAXED );
    __atomic_add_fetch( &paced_ms[taking], spent, __ATOMIC_RELAXED );
    __atomic_add_fetch( &paced_times, 1, __ATOMIC_RELAXED );
    tell_of_wait( name, spent );
    errno = error;
}

/* While memory is short the kernel's own copy of what was read is given up at once: the program has
 * its bytes, and the kernel would rather compress the program's memory than let go of that.
 *
 * How much of what a program reads could be pages of the file in place of a copy: that needs the
 * memory to lie in its pages as what is read lies in the file's. Only told, for the report. And what
 * has been read is in memory now, so whoever read it may have to wait. */
void keeper_read( int fd, const void *buffer, uint64_t offset, size_t size )
{
    if (size < PIECE) return;
    if (fd >= 0 && __atomic_load_n( &low, __ATOMIC_RELAXED )) posix_fadvise( fd, offset, size, POSIX_FADV_DONTNEED );
    __atomic_add_fetch( &read_large, size, __ATOMIC_RELAXED );
    if (!(((uintptr_t)buffer ^ offset) & (PAGE - 1))) __atomic_add_fetch( &read_alike, size, __ATOMIC_RELAXED );
    pace_loading( size, 0 );
}

/* Who took how much is told, to find what a game's memory is made of. */
static void count_taken( size_t size )
{
    char name[16] = "";
    unsigned int i;

    prctl( PR_GET_NAME, name, 0, 0, 0 );
    for (i = 0; i < sizeof(name) - 1 && name[i]; i++) if ((unsigned char)name[i] <= ' ') name[i] = '_';
    if (!name[0]) strcpy( name, "others" );
    if (pthread_mutex_trylock( &paced_lock )) return;
    for (i = 0; i < PACE_NAMES - 1; i++) if (!took[i].name[0] || !strcmp( took[i].name, name )) break;
    strcpy( took[i].name, i < PACE_NAMES - 1 ? name : "others" );
    took[i].bytes += size;
    pthread_mutex_unlock( &paced_lock );
}

void keeper_take( size_t size )
{
    const int error = errno;

    if (size < LARGE_TAKE) return;
    count_taken( size );
    errno = error;
    pace_loading( size, 1 );
}

void keeper_spare(void) { spared = 1; }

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
    {
        way = filed || (reclaim_fd = open( "/proc/self/reclaim", O_WRONLY | O_CLOEXEC )) == -1 ? -1 : 1;
    }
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

static int left_of_memory(void)
{
    uintptr_t total = 0, available = 0, swap = 0, swap_free = 0;
    int fd = open( "/proc/meminfo", O_RDONLY | O_CLOEXEC );
    ssize_t count = fd == -1 ? 0 : read( fd, text, 1023 );
    char *at;

    if (fd != -1) close( fd );
    text[count > 0 ? count : 0] = 0;
    if ((at = strstr( text, "MemTotal:" ))) number( at + strspn( at, "MemTotal: " ), &total, 10 );
    if ((at = strstr( text, "MemAvailable:" ))) number( at + strspn( at, "MemAvailable: " ), &available, 10 );
    if ((at = strstr( text, "SwapTotal:" ))) number( at + strspn( at, "SwapTotal: " ), &swap, 10 );
    if ((at = strstr( text, "SwapFree:" ))) number( at + strspn( at, "SwapFree: " ), &swap_free, 10 );
    has_swap = swap != 0;
    crowded = swap && swap_free < swap / 3;
#ifdef KEEPER_TEST
    if (keeper_test_crowded) crowded = 1;
#endif
    tight = available && available < total / 10;
    __atomic_store_n( &low, available && available < total / 6, __ATOMIC_RELAXED );
#ifdef KEEPER_TEST
    if (keeper_test_crowded) __atomic_store_n( &low, 1, __ATOMIC_RELAXED );
#endif
    if (crowded || (available && available < total / 6)) return SHORT;
    /* With a quarter of it free nothing is won by having less in it, and what is taken out costs
     * time when it is needed again. */
    return !hurried && available > total / 4 ? PLENTY : ENOUGH;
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

/* For a phone with little memory: large memory is of a file from the start, and the kernel writes it
 * out and reads it again by itself, as with any file. Nothing is copied or put in place of anything,
 * which phones went off while doing; the disk is written to even while there is room. */
int keeper_back( void *addr, size_t size )
{
    unsigned int i;
    int done = 0;

    if (backing == -1 || size < LARGE_TAKE || (((uintptr_t)addr | size) & (PAGE - 1))) return 0;
    /* The caller holds a lock that all of the program's threads need, so the disk is not asked here
     * how much room it has, and the file grows seldom. */
    pthread_mutex_lock( &backing_lock );
    for (i = 0; i < BACKED_SPANS && spans[i].size; i++) {}
    /* what was promised before may not have been written yet, and takes its room as well */
    if (i < BACKED_SPANS && backed + size <= BACKED_MOST &&
        __atomic_load_n( &disk_free, __ATOMIC_RELAXED ) >
            KEEP_FREE + size + (backed > __atomic_load_n( &on_disk, __ATOMIC_RELAXED ) ? backed - on_disk : 0) &&
        (backing_end + (off_t)size <= backing_size || !ftruncate( backing, backing_end + size + BACKED_STEP )))
    {
        if (backing_end + (off_t)size > backing_size) backing_size = backing_end + size + BACKED_STEP;
        if (mmap( addr, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, backing, backing_end ) != MAP_FAILED)
        {
            spans[i].addr = (uintptr_t)addr;
            spans[i].size = size;
            spans[i].place = backing_end;
            backing_end += size;
            backed += size;
            done = 1;
        }
        /* a mapping that failed may have left a hole */
        else if (mmap( addr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS, -1, 0 ) == MAP_FAILED)
            done = -1;
    }
    pthread_mutex_unlock( &backing_lock );
    return done;
}

/* What was given up is cut out of the file: places in it are never used again, so there is no hurry. */
void keeper_punch(void)
{
    off_t from, length;

    pthread_mutex_lock( &punching );
    for (;;)
    {
        pthread_mutex_lock( &backing_lock );
        if (!punch_count)
        {
            pthread_mutex_unlock( &backing_lock );
            pthread_mutex_unlock( &punching );
            return;
        }
        from = punches[--punch_count].from;
        length = punches[punch_count].length;
        pthread_mutex_unlock( &backing_lock );
        fallocate( backing, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, from, length );
    }
}

/* The program has given these up. A stretch that is given up in parts stays known for the rest. */
void keeper_unback( const void *addr, size_t size )
{
    const uintptr_t from = (uintptr_t)addr, to = from + size;
    unsigned int i, spare = 0;

    if (backing == -1) return;
    pthread_mutex_lock( &backing_lock );
    for (i = 0; i < BACKED_SPANS; i++)
    {
        const uintptr_t first = spans[i].addr, last = first + spans[i].size;
        const uintptr_t start = first > from ? first : from;
        const uintptr_t end = last < to ? last : to;
        off_t place;

        if (!spans[i].size || start >= end) continue;
        place = spans[i].place + (off_t)(start - first);
        if (punch_count < PUNCHES)
        {
            punches[punch_count].from = place;
            punches[punch_count++].length = end - start;
        }
        else fallocate( backing, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, place, end - start );
        backed -= end - start;
        if (start == first)
        {
            spans[i].addr = end;
            spans[i].size = last - end;
            spans[i].place += end - first;
            continue;
        }
        spans[i].size = start - first;
        if (end == last) continue;
        /* a hole in the middle: what is behind it needs a note of its own */
        while (spare < BACKED_SPANS && spans[spare].size) spare++;
        if (spare == BACKED_SPANS)
        {
            backed -= last - end;    /* it stays in the file until the program ends */
            continue;
        }
        spans[spare].addr = end;
        spans[spare].size = last - end;
        spans[spare].place = place + (off_t)(end - start);
    }
    pthread_mutex_unlock( &backing_lock );
}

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

/* Whether who takes much memory is to wait: with hardly any free and hardly room for compressed
 * memory, and only as long as the disk can take more, or waiting would be in vain. */
static int weigh(void)
{
    const int level = left_of_memory();
    int press;

    press = crowded && low && !filed;
    if (press && (may_write <= BATCH * PIECE || !has_room( BATCH * PIECE )))
    {
        stop_pacing( milliseconds() );
        press = 0;
    }
    __atomic_store_n( &pressing, press, __ATOMIC_RELAXED );
    return level;
}

/* After a write that failed nothing is known of what the file holds there: all of it is written the
 * next time. */
static void forget_sums( uintptr_t addr )
{
    struct region *region = find_region( addr, 0 );

    memset( region->sums[(addr - region->start) / PIECE], 0, sizeof(*region->sums) );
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
            uint32_t sum = sum_of( copy + i * PAGE, PAGE );
            if (known && (pages[i] & (PRESENT | OF_A_FILE)) == (PRESENT | OF_A_FILE) && sums[i] == sum) break;
            sums[i] = sum;
        }
        if (i > from)
        {
            if (!write_whole( copy + from * PAGE, (i - from) * PAGE, place_of( addr ) + from * PAGE ))
            {
                forget_sums( addr );
                return 0;
            }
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
    int written = 0, failed;
    char zero[BATCH], good[BATCH], plain[BATCH];
    int64_t from;

    sign_of_life();
    /* Whoever waits for Wine's lock must not wait for a thread that everybody else goes before. */
    setpriority( PRIO_PROCESS, 0, 0 );
    for (i = 0; i < count; i++)
    {
        int prot;

        if ((plain[i] = keeper_hold( (void *)addrs[i], PIECE, &prot ))) keeper_let_go();
    }
    setpriority( PRIO_PROCESS, 0, 15 );
    for (i = 0; i < count; i++)
    {
        char *copy = copies + i * PIECE;
        int state;

        good[i] = zero[i] = 0;
        if (!plain[i])
        {
            find_piece( addrs[i], 1 )->state |= STAYS;
            continue;
        }
        from = milliseconds();
        state = take_copy( copy, addrs[i] );
        spent_copying += milliseconds() - from;
        if (!state) continue;
        if ((zero[i] = good[i] = is_zero( copy, PIECE ))) continue;
        state = find_piece( addrs[i], 1 )->state;
        from = milliseconds();
        good[i] = write_piece( addrs[i], copy, (state & (MOVED | LOST)) == MOVED, &written );
        spent_writing += milliseconds() - from;
    }
    /* what did not get there must not be relied on */
    from = milliseconds();
    /* The file has no name and need not outlast anything, so neither what is noted about it nor the
     * disk's own cache has to be written out. Errors of writing are told all the same. */
    failed = written && sync_file_range( file, 0, 0, SYNC_FILE_RANGE_WAIT_BEFORE | SYNC_FILE_RANGE_WRITE |
                                         SYNC_FILE_RANGE_WAIT_AFTER ) && (errno != ENOSYS || fdatasync( file ));
    spent_writing += milliseconds() - from;
    if (failed)
    {
        for (i = 0; i < count; i++) if (good[i] && !zero[i]) forget_sums( addrs[i] );
        madvise( copies, BATCH * PIECE, MADV_DONTNEED );
        return;
    }
    from = milliseconds();
    setpriority( PRIO_PROCESS, 0, 0 );
    for (i = 0; i < count; i++)
    {
        struct piece *piece = find_piece( addrs[i], 0 );

        if (!good[i]) continue;
        __atomic_or_fetch( &piece->state, EVER, __ATOMIC_ACQ_REL );
        if (!replace( addrs[i], copies + i * PIECE, zero[i] ))
        {
            if (piece->level < 15) piece->level++;
            /* written in vain: one that is in use is not tried again at once */
            if ((piece->state & KIND) == USED) piece->round = now + (2u << (piece->level < 6 ? piece->level : 6));
            continue;
        }
        __atomic_add_fetch( &freed, PIECE, __ATOMIC_RELAXED );
        if (!zero[i]) __atomic_or_fetch( &piece->state, MOVED | SEEN, __ATOMIC_ACQ_REL );
        /* if it is there at the next look, the program wanted it back */
        piece->state = (piece->state & ~KIND) | TRIED;
        piece->round = now;
    }
    setpriority( PRIO_PROCESS, 0, 15 );
    spent_replacing += milliseconds() - from;
    for (i = 0; written && i < count; i++)
        if (good[i] && !zero[i]) posix_fadvise( file, place_of( addrs[i] ), PIECE, POSIX_FADV_DONTNEED );
    madvise( copies, BATCH * PIECE, MADV_DONTNEED );
}

static void punch( off_t from, off_t length )
{
    if (length) fallocate( file, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, from, length );
}

/* Room of what the program has given back since. It has to be gone twice in a row, and never on the
 * word of a list that was not whole: what is taken for given back is lost. */
static size_t give_back(void)
{
    size_t kept = 0;
    off_t from = 0, length = 0;          /* of neighbours that are given back in one go */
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
                const off_t place = ((off_t)i << REGION_BITS) + (off_t)k * PIECE;

                if (from + length != place)
                {
                    punch( from, length );
                    from = place;
                    length = 0;
                }
                length += PIECE;
                __atomic_and_fetch( &piece->state, (uint8_t)~(MOVED | LOST), __ATOMIC_ACQ_REL );
                piece->level = 0;
            }
            __atomic_and_fetch( &piece->state, (uint8_t)~SEEN, __ATOMIC_ACQ_REL );
        }
    }
    punch( from, length );
    return kept;
}

static unsigned int due( unsigned int wait, unsigned int level )
{
    return now + (wait << (level < most_level ? level : most_level));
}

static int is_due( unsigned int round ) { return (int16_t)(now - round) >= 0; }

struct round_counts { size_t held, compressed, tried, back; };

/* For the disk. What is mostly compressed and was never wanted back goes [first]. */
static void for_the_disk( uintptr_t addr, int first )
{
    if (first)
    {
        if (cold_count < COLD_ROOM) cold[cold_count++] = addr;
    }
    else if (later_count < COLD_ROOM) later[later_count++] = addr;
}

/* The others behind the first, as far as there is room. */
static void line_up(void)
{
    size_t i;

    for (i = 0; i < later_count && cold_count < COLD_ROOM; i++) cold[cold_count++] = later[i];
    later_count = 0;
}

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

        sign_of_life();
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
            if (present && swapped) partly++;
            if (!(piece = find_piece( addr, 1 ))) continue;
            if (wait && !away) piece->state = present ? piece->state | HERE : piece->state & ~HERE;
            /* With no room left, a piece that is mostly compressed goes like one that is all so. */
            if (!present || (wait && crowded && swapped > present && !(piece->state & STAYS)))
            {
                if ((piece->state & KIND) != TRIED)
                {
                    piece->state = (piece->state & ~KIND) | TRIED;
                    piece->round = now;
                }
                else if (!(piece->state & STAYS) && (uint16_t)(now - piece->round) >= wait)
                    for_the_disk( addr, !piece->level );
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
                if (crowded)
                {
                    /* Nothing can be tried: what has lain long enough goes to the disk as it is, after
                     * what is compressed, and not much of it while much comes back. */
                    if (is_due( piece->round + MOSTLY ) && !(piece->state & STAYS) && present + swapped >= PAGES / 2 &&
                        (area->ours || area->end - area->start >= LARGE) && resident_left &&
                        !(much_back && piece->level))
                    {
                        resident_left--;
                        for_the_disk( addr, 0 );
                    }
                    continue;
                }
                if (!is_due( piece->round ) || !*budget || (calm && piece->level)) continue;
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
            /* What is compressed already goes to the disk. More of it would have no room, so what was
             * not missed waits for its turn for the disk. */
            if (wait && crowded)
            {
                piece->state = (piece->state & ~KIND) | USED;
                piece->round = now;
                continue;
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
    int step, all = left_of_memory() == SHORT;  /* and a small one is back soon */

    /* what is asked for in the first step is gone in the second */
    for (step = 0; step < 2; step++)
    {
        read_areas();
        cold_count = 0;
        later_count = 0;
        for (i = 0; i < area_count; i++)
        {
            budget = ~(size_t)0;
            look( &areas[i], &counts, &budget, 0 );
        }
        line_up();
        give_back();
        if (!step && counts.held + counts.compressed < SMALL) all = 1;
    }
    if (!filed && has_room( cold_count * PIECE ))
    {
        size_t kept = 0;

        /* what it uses all the time stays compressed while there is room, not to wear out the disk */
        for (i = 0; i < cold_count; i++) if (all || !find_piece( cold[i], 1 )->level) cold[kept++] = cold[i];
        for (i = 0; i < kept && may_write > BATCH * PIECE; i += BATCH)
            move( cold + i, kept - i < BATCH ? kept - i : BATCH );
    }
}

/* Of each page, one byte. That brings it back, and here a page that is gone is only an error. */
static void look_at( struct iovec *pages, unsigned int count )
{
    static char bytes[IOV_MAX];
    unsigned int done = 0;

    while (done < count)
    {
        struct iovec to = { bytes, count - done };
        const ssize_t seen = process_vm_readv( getpid(), &to, 1, pages + done, count - done, 0 );

        if (seen == -1 && errno != EFAULT) return;
        done += seen > 0 ? seen : 1;
    }
}

/* The program goes on after it was stopped, and what it had in memory may be compressed or on the
 * disk by now. By itself it would come back page after page, and the program would wait for each.
 * First what it is known to use, then the rest if there is room for it. */
static void bring_back(void)
{
    static struct iovec pages[IOV_MAX];
    static const uint8_t levels[] = { 15, 3, 1, 0 };
    unsigned int count = 0, step, page;
    int i, k;

    /* Where there is no room, what comes back pushes out what is in use: it comes when asked for. */
    left_of_memory();
    if (crowded) return;
    setpriority( PRIO_PROCESS, 0, 0 );
    for (step = 1; step < sizeof(levels) && (levels[step] || left_of_memory() != SHORT); step++)
    {
        for (i = 0; i < region_count; i++)
        {
            for (k = 0; k < (int)IN_REGION; k++)
            {
                struct piece *piece = &regions[i].pieces[k];
                const uintptr_t addr = regions[i].start + (uintptr_t)k * PIECE;

                if (!(piece->state & HERE) || piece->level < levels[step]) continue;
                if (piece->level >= levels[step - 1] && step > 1) continue;
                if (piece->state & MOVED) posix_fadvise( file, place_of( addr ), PIECE, POSIX_FADV_WILLNEED );
                for (page = 0; page < PAGES; page++)
                {
                    pages[count].iov_base = (void *)(addr + page * PAGE);
                    pages[count++].iov_len = 1;
                }
                piece->state = (piece->state & ~(KIND | STAYS)) | USED;
                piece->round = now + 6;
                if (count < IOV_MAX) continue;
                look_at( pages, count );
                count = 0;
                /* the player has changed his mind */
                if (asked_to_rest && *asked_to_rest != rest_seen) goto done;
            }
        }
        look_at( pages, count );
        count = 0;
    }
done:
    setpriority( PRIO_PROCESS, 0, 15 );
}

/* What the app shows of each program. */
static void tell( const struct round_counts *counts, size_t kept )
{
    unsigned int i;
    int fd, count = snprintf( text, 2048, "held %zu compressed %zu disk %zu left %lld rests %u way %d wrote %llu crowded %d gap %u read %llu alike %llu busy %llu partly %zu\n", counts->held * 4,
                              counts->compressed * 4, kept * 64, (long long)(may_write >> 10), rests, way, (unsigned long long)(wrote >> 10), crowded,
                              crowded && gap > GAP_CROWDED ? GAP_CROWDED : gap,
                              (unsigned long long)(__atomic_load_n( &read_large, __ATOMIC_RELAXED ) >> 10),
                              (unsigned long long)(__atomic_load_n( &read_alike, __ATOMIC_RELAXED ) >> 10),
                              (unsigned long long)busy, partly * 64 );

    /* how long threads were held back while reading and while taking memory, and which */
    count--;    /* in place of the end of the line */
    count += snprintf( text + count, 2048 - count, " paced_read %llu paced_take %llu paced_times %llu paced_gave %llu",
                       (unsigned long long)__atomic_load_n( &paced_ms[0], __ATOMIC_RELAXED ),
                       (unsigned long long)__atomic_load_n( &paced_ms[1], __ATOMIC_RELAXED ),
                       (unsigned long long)__atomic_load_n( &paced_times, __ATOMIC_RELAXED ),
                       (unsigned long long)__atomic_load_n( &paced_gave, __ATOMIC_RELAXED ) );
    if (!pthread_mutex_trylock( &paced_lock ))
    {
        for (i = 0; i < PACE_NAMES && paced[i].name[0]; i++)
            count += snprintf( text + count, 2048 - count, " by:%s %llu", paced[i].name, (unsigned long long)paced[i].ms );
        for (i = 0; i < PACE_NAMES && took[i].name[0]; i++)
            count += snprintf( text + count, 2048 - count, " took:%s %llu", took[i].name, (unsigned long long)(took[i].bytes >> 10) );
        pthread_mutex_unlock( &paced_lock );
    }
    count += snprintf( text + count, 2048 - count, " backed %llu", (unsigned long long)(backed >> 10) );
    count += snprintf( text + count, 2048 - count, " copying %llu writing %llu replacing %llu",
                       (unsigned long long)spent_copying, (unsigned long long)spent_writing, (unsigned long long)spent_replacing );
    /* which kernel, as the way of compressing depends on it */
    count += snprintf( text + count, 2048 - count, " kernel_major %u kernel_minor %u kernel_patch %u",
                       (unsigned int)kernel[0], (unsigned int)kernel[1], (unsigned int)kernel[2] );
    text[count++] = '\n';

    if ((fd = open( state_name, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600 )) == -1) return;
    if (write( fd, text, count ) == count && ftruncate( fd, count )) {}
    close( fd );
}

static void look_at_disk(void)
{
    struct statvfs disk;

    if (!fstatvfs( backing != -1 ? backing : file, &disk ))
        __atomic_store_n( &disk_free, (uint64_t)disk.f_bavail * disk.f_frsize, __ATOMIC_RELAXED );
    {
        struct stat st;

        if (backing != -1 && !fstat( backing, &st ))
            __atomic_store_n( &on_disk, (uint64_t)st.st_blocks * 512, __ATOMIC_RELAXED );
    }
}

/* Where large memory is of a file from the start there is nothing to look for and nothing to move:
 * what was given up is cut out of the file, and the app is told how much lies there. */
static void *keep_filed( void *arg )
{
    static const struct round_counts nothing;
    unsigned int turn;

    setpriority( PRIO_PROCESS, 0, 15 );
    for (turn = 0;; turn++)
    {
        keeper_punch();
        /* notes whether memory is short: what was read is let go of then, see keeper_read() */
        left_of_memory();
        if (asked_to_rest && *asked_to_rest != rest_seen)
        {
            rest_seen = *asked_to_rest;
            put_all_away();
            rests++;
            turn = 0;
        }
        if (!(turn % 10))
        {
            look_at_disk();
            tell( &nothing, 0 );
        }
        rest( hurried ? pace : 500 );
    }
    return arg;
}

static void *keep( void *arg )
{
    size_t budget = 4096, most = 0, held = 0, i;
    unsigned int times = 1;
    int idle = 0, why;
    int64_t waited = 0;
    static const struct round_counts nothing;

    setpriority( PRIO_PROCESS, 0, 15 );
    /* the app sees from now on that there is somebody to ask */
    tell( &nothing, 0 );
    why = wait_for( 3 );
    for (;; waited = milliseconds(), why = wait_for( times ), waited = milliseconds() - waited)
    {
        struct round_counts counts = { 0, 0, 0, 0 };
        size_t lines, left, all, kept, given;
        unsigned int wait;
        int memory;

        now++;
        if (calm) calm--;
        if (away) away--;
        if (why == STARTED_AGAIN)
        {
            bring_back();
            /* that may have taken long */
            last_sign = 0;
            was_stopped = 0;
            away = 0;
            /* what it does now says little of what it will do */
            calm = 3;
        }
        else if (why == ASKED)
        {
            rest_seen = *asked_to_rest;
            put_all_away();
            rests++;
            away = 3;
        }
        lines = read_areas();
        /* The program is busy bringing things back: that is what stutters, so less is tried. How fast
         * the disk is written to is the disk's to say: a program that loads brings much in too. */
        if (strain > MOST_BACK)
        {
            budget = budget / 4;
            calm = 2;
        }
        if (budget < LEAST) budget = LEAST;
        memory = left_of_memory();
        /* how many rounds a piece must not be missed before it goes to the disk */
        wait = crowded ? 2 : memory == SHORT ? 3 : 6;
        if (may_write < FIRST_WRITE)
        {
            /* a wait that ended early earns only what has passed */
            const int64_t meant = (int64_t)(crowded ? pace / 5 : pace) * times;
            may_write += HOUR_WRITE / 3600000 * (waited < meant ? waited : meant);
        }
        decided_level = memory;
        decided_crowded = crowded;
        /* the aim is a quarter of what it once took: above that it is tried harder */
        most_level = held * 4 > most ? 4 : 6;
        left = given = memory == PLENTY ? 0 : budget;
        cold_count = 0;
        later_count = 0;
        partly = 0;
        much_back = strain > MOST_BACK;
        if (much_back) resident_most = resident_most / 4 > BATCH ? resident_most / 4 : BATCH;
        else if (resident_most < CROWDED_IN_A_ROUND) resident_most *= 2;
        resident_left = resident_most;
        for (i = 0; i < area_count; i++) look( &areas[i], &counts, &left, wait );
        line_up();
        kept = give_back();
        all = counts.held + counts.compressed + kept * PAGES;
        if (all > most) most = all;
        held = counts.held;

        if (!filed && memory != PLENTY && lines < MOST_AREAS && has_room( cold_count * PIECE ))
        {
            const size_t most_now = crowded ? CROWDED_IN_A_ROUND : IN_A_ROUND;
            const int64_t began = milliseconds();
            size_t count;

            /* The disk and the processor are the game's too: as much as the phone bears, and after a
             * while the program is looked at again. */
            for (i = 0; i < cold_count && i < most_now && may_write > BATCH * PIECE; i += count)
            {
                const int64_t from = milliseconds();

                if (!hurried && from - began >= pace) break;
                /* what is written is in memory once more while it is */
                count = tight ? BATCH / 2 : BATCH;
                if (count > cold_count - i) count = cold_count - i;
                move( cold + i, count );
                busy += milliseconds() - from;
                give_way( milliseconds() - from );
                if (asked_to_rest && *asked_to_rest != rest_seen) break;
            }
        }
        tell( &counts, kept );
        /* a small one is looked after less often, and so is one that has long settled */
        times = all < 4096 || memory == PLENTY ? 4 : counts.tried || cold_count || counts.held * 4 > most ? 1 : 2;
        /* looking costs as well, so there is a hurry only while memory is short */
        if (memory != SHORT && !hurried) times *= 2;

        /* tried in vain: the program is using most of it, so there is no hurry */
        if (counts.back * 2 > given) budget /= 2;
        else if (!calm && !crowded && counts.back * 8 < given && budget < 65536) budget *= 2;
        /* no way to have memory compressed on this phone */
        if (now > 8 && memory != PLENTY && counts.held > 4096 && !counts.compressed && !kept && !(way && has_swap) && ++idle > 40)
        {
            /* nothing will be given up any more */
            __atomic_store_n( &pressing, 0, __ATOMIC_RELAXED );
            /* the app shall not wait for this one */
            unlink( state_name );
            return NULL;
        }
    }
    return arg;
}

/* By the name of a thread, which holds no more than fifteen letters. */
static int is_steam( const char *name )
{
    static const char *const names[] = { "steam.exe", "steamwebhelper.", "steamservice.ex", "steamerrorrepor" };
    unsigned int i;

    for (i = 0; i < sizeof(names) / sizeof(*names); i++) if (!strcasecmp( name, names[i] )) return 1;
    return 0;
}

void keeper_start(void)
{
    const char *folder = getenv( "GAMEDECK_KEEP" ), *value;
    char name[512];
    sigset_t all, old;
    pthread_attr_t attr;
    pthread_t thread;
    struct stat st;
    struct utsname uts;

    if (!folder || !*folder || file != -1 || sysconf( _SC_PAGESIZE ) != PAGE) return;
    if ((value = getenv( "GAMEDECK_KEEP_PACE" )) && atoi( value ) > 0)
    {
        pace = atoi( value );
        hurried = 1;
    }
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
    later = room( COLD_ROOM * sizeof(*later) );
    copies = room( BATCH * PIECE );
    if (!areas || !cold || !later || !copies) return;
    if (!uname( &uts ))
    {
        const char *at = uts.release;
        unsigned int i;

        for (i = 0; i < 3; i++)
        {
            at = number( at, &kernel[i], 10 );
            if (*at == '.') at++;
        }
    }

    filed = (value = getenv( "GAMEDECK_KEEP_WAY" )) && !strcmp( value, "file" );
    find_way();
    /* Steam's programs need little, and what they write would go to the disk all the same. */
    if (filed && !prctl( PR_GET_NAME, name, 0, 0, 0 ) && is_steam( name ))
        way = -1;
    else if (filed)
    {
        snprintf( name, sizeof(name), "%s/big-%u", folder, (unsigned int)getpid() );
        unlink( name );
        backing = open( name, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600 );
        unlink( name );
    }
    asked_to_rest = dlsym( RTLD_DEFAULT, "gamedeck_rest_asked" );

    /* no signal of the program may end up on this thread */
    sigfillset( &all );
    pthread_sigmask( SIG_SETMASK, &all, &old );
    pthread_attr_init( &attr );
    pthread_attr_setdetachstate( &attr, PTHREAD_CREATE_DETACHED );
    pthread_attr_setstacksize( &attr, 256 * 1024 );
    look_at_disk();
    pthread_create( &thread, &attr, filed ? keep_filed : keep, NULL );
    pthread_attr_destroy( &attr );
    pthread_sigmask( SIG_SETMASK, &old, NULL );
}


/*
 * Code of x86 programs, laid out so that it can be mapped.
 *
 * The files of programs are not, so each process would read its own copy into memory that only it
 * has. Kept once more in a file of the app, page by page, all processes share it, and the kernel
 * drops what nobody runs and reads it again without asking. Only what is looked at gets into the
 * file, so the next time it also tells what will be wanted, and all of that is read ahead. Each piece
 * has a sum: one that the phone did not finish writing is not taken. That can only be found out once
 * for each time that the phone was switched on.
 */
#define HEADER_ROOM( count ) (((count) * sizeof(struct kept_piece) + PAGE - 1) & ~(size_t)(PAGE - 1))
#define RELOCATED 1                      /* in place of a boot */

struct kept_piece
{
    uint64_t sum;                        /* 0: it is not here */
    uint64_t boot;                       /* that it was last looked at in */
};

struct kept_code
{
    int    fd;
    size_t count;
    struct kept_piece *pieces;
};

/* Another number each time the phone is switched on, 0 if it does not tell. */
#ifdef KEEPER_TEST
extern uint64_t keeper_test_boot;
static uint64_t this_boot(void) { return keeper_test_boot; }
#else
static uint64_t this_boot(void)
{
    static uint64_t boot;
    static int known;

    if (!__atomic_load_n( &known, __ATOMIC_ACQUIRE ))
    {
        char name[37] = "";
        uintptr_t first = 0, second = 0;
        int fd = open( "/proc/sys/kernel/random/boot_id", O_RDONLY | O_CLOEXEC );

        /* 8-4-4-4-12 digits: the first group and the last */
        if (fd != -1)
        {
            if (read( fd, name, 36 ) == 36)
            {
                number( name, &first, 16 );
                number( name + 24, &second, 16 );
            }
            close( fd );
        }
        boot = first ^ second;
        if (boot == RELOCATED) boot = 0;
        __atomic_store_n( &known, 1, __ATOMIC_RELEASE );
    }
    return boot;
}
#endif

/* What was relocated depends on how far it was moved, [delta], too: it has a place of its own for
 * each. Who is moved by nothing shares the place of what needs no change. */
struct kept_code *kept_code_open( int source, int64_t offset, size_t size, uint64_t delta )
{
    const char *folder = getenv( "GAMEDECK_KEEP_CODE" );
    size_t count = (size + PIECE - 1) / PIECE, all = HEADER_ROOM( count ) + ((size + PAGE - 1) & ~(size_t)(PAGE - 1)), i;
    struct kept_code *code;
    struct stat st, there;
    char name[512];
    int length;

    if (!folder || !*folder || fstat( source, &st ) || sysconf( _SC_PAGESIZE ) != PAGE) return NULL;
    if (!(code = malloc( sizeof(*code) ))) return NULL;
    length = snprintf( name, sizeof(name), "%s/%llx-%llx-%llx.%lx-%llx-%zx.2", folder, (unsigned long long)st.st_dev,
                       (unsigned long long)st.st_ino, (unsigned long long)st.st_ctim.tv_sec, (long)st.st_ctim.tv_nsec,
                       (unsigned long long)offset, size );
    if (delta && length > 0 && (size_t)length < sizeof(name))
        snprintf( name + length, sizeof(name) - length, "r%llx", (unsigned long long)delta );
    code->count = count;
    if ((code->fd = open( name, O_RDWR | O_CREAT | O_CLOEXEC, 0600 )) != -1)
    {
        /* the app removes those that were not used for longest */
        futimens( code->fd, NULL );
        if (!fstat( code->fd, &there ) && (there.st_size == (off_t)all || !ftruncate( code->fd, all )))
        {
            code->pieces = mmap( NULL, HEADER_ROOM( count ), PROT_READ | PROT_WRITE, MAP_SHARED, code->fd, 0 );
            if (code->pieces != MAP_FAILED)
            {
                /* Piece by piece: of a long stretch the kernel only reads the beginning. */
                for (i = 0; i < count; i++)
                {
                    const int known = kept_code_known( code, i );

                    if (known == KEPT_HERE) posix_fadvise( code->fd, HEADER_ROOM( count ) + i * PIECE, PIECE, POSIX_FADV_WILLNEED );
                    if (known == KEPT_ELSEWHERE) posix_fadvise( source, offset + i * PIECE, PIECE, POSIX_FADV_WILLNEED );
                }
                return code;
            }
        }
        close( code->fd );
    }
    free( code );
    return NULL;
}

void kept_code_close( struct kept_code *code )
{
    if (!code) return;
    munmap( code->pieces, HEADER_ROOM( code->count ));
    close( code->fd );
    free( code );
}

int kept_code_known( struct kept_code *code, size_t index )
{
    if (__atomic_load_n( &code->pieces[index].sum, __ATOMIC_ACQUIRE )) return KEPT_HERE;
    return __atomic_load_n( &code->pieces[index].boot, __ATOMIC_RELAXED ) == RELOCATED ? KEPT_ELSEWHERE : 0;
}

void kept_code_relocated( struct kept_code *code, size_t index )
{
    if (!kept_code_known( code, index )) __atomic_store_n( &code->pieces[index].boot, RELOCATED, __ATOMIC_RELAXED );
}

void *kept_code_map( struct kept_code *code, size_t index, size_t size )
{
    const uint64_t boot = this_boot();
    size_t done;
    char *data;

    for (done = 0; done < size; done += PIECE)
        if (kept_code_known( code, index + done / PIECE ) != KEPT_HERE) return NULL;
    data = mmap( NULL, size, PROT_READ, MAP_PRIVATE, code->fd, HEADER_ROOM( code->count ) + index * PIECE );
    if (data == MAP_FAILED) return NULL;
    for (done = 0; done < size; done += PIECE)
    {
        struct kept_piece *piece = &code->pieces[index + done / PIECE];

        if (boot && __atomic_load_n( &piece->boot, __ATOMIC_ACQUIRE ) == boot) continue;
        if (sum_of( data + done, size - done < PIECE ? size - done : PIECE ) == piece->sum)
        {
            __atomic_store_n( &piece->boot, boot, __ATOMIC_RELEASE );
            continue;
        }
        /* whoever needs it writes it anew */
        __atomic_store_n( &piece->sum, 0, __ATOMIC_RELEASE );
        munmap( data, size );
        return NULL;
    }
    return data;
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
    __atomic_store_n( &code->pieces[index].boot, this_boot(), __ATOMIC_RELEASE );
    __atomic_store_n( &code->pieces[index].sum, sum_of( data, size ), __ATOMIC_RELEASE );
    return 1;
}
