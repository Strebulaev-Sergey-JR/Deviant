/* Tries native/wine/keeper.c without Wine: threads read, write, take and free memory while it moves
 * that away, and all of it has to stay right. */
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../keeper.h"

#define PIECE 65536u
#define MB    ((size_t)1 << 20)

enum { NEVER = 256, SOMETIMES = 64, OFTEN = 24, EMPTY = 64, CODE = 16 };

static pthread_mutex_t lock;
static struct { char *start; size_t size; int prot; } known[8];
static int known_count, failures;
int gamedeck_rest_asked;  /* as native/rest has it */
uint64_t keeper_test_boot = 7;
int keeper_test_crowded;
static atomic_int stop;
static atomic_ulong waited, wrong;

static void check( const char *name, int good )
{
    printf( "%s %s\n", good ? "ok    " : "FAILED", name );
    failures += !good;
}

/* The part of Wine. */
int keeper_hold( void *addr, size_t size, int *prot )
{
    int i;

    pthread_mutex_lock( &lock );
    for (i = 0; i < known_count; i++)
    {
        if ((char *)addr < known[i].start || (char *)addr + size > known[i].start + known[i].size) continue;
        *prot = known[i].prot;
        return 1;
    }
    pthread_mutex_unlock( &lock );
    return 0;
}

void keeper_let_go(void) { pthread_mutex_unlock( &lock ); }

static __thread int refused;             /* as a thread that holds the loader's lock */
int keeper_may_wait(void) { return !refused; }

static int prot_of( const char *addr )
{
    int i;

    for (i = 0; i < known_count; i++)
        if (addr >= known[i].start && addr < known[i].start + known[i].size) return known[i].prot;
    return 0;
}

static void fault( int number, siginfo_t *info, void *context )
{
    char *page = (char *)((uintptr_t)info->si_addr & ~(uintptr_t)4095);

    (void)context;
    pthread_mutex_lock( &lock );
    if (!keeper_moves( page ) || !(prot_of( page ) & PROT_WRITE)) { signal( number, SIG_DFL ); }
    else mprotect( page, 4096, prot_of( page ));
    pthread_mutex_unlock( &lock );
    atomic_fetch_add( &waited, 1 );
}

static char *take( size_t megabytes, int prot )
{
    /* 64 KB and more, as Windows gives it out */
    char *ptr = mmap( NULL, megabytes * MB + PIECE, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0 );

    ptr = (char *)(((uintptr_t)ptr + PIECE - 1) & ~(uintptr_t)(PIECE - 1));
    pthread_mutex_lock( &lock );
    known[known_count].start = ptr;
    known[known_count].size = megabytes * MB;
    known[known_count++].prot = prot;
    pthread_mutex_unlock( &lock );
    return ptr;
}

/* What does not become small by being compressed, as in a game. */
static uint64_t value( size_t n ) { n = (n + 1) * 0x9E3779B97F4A7C15ull; return (n ^ n >> 29) * 0xBF58476D1CE4E5B9ull; }

static uint64_t next( uint64_t *seed )
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 7;
    return *seed ^= *seed << 17;
}

/* Every page of this has a counter that has to go up by one each time, and a copy of it. */
struct toucher { char *start; size_t pages; unsigned int part, parts, pause; uint32_t *counts; };

static void *touch( void *arg )
{
    struct toucher *t = arg;
    uint64_t seed = 88172645463325252ull + t->part;

    while (!stop)
    {
        int i;
        for (i = 0; i < 256; i++)
        {
            size_t page = next( &seed ) % (t->pages / t->parts) * t->parts + t->part;
            volatile uint64_t *at = (volatile uint64_t *)(t->start + page * 4096);
            uint32_t count = t->counts[page];

            if (at[0] != count || at[511] != value( count ) || at[256] != page) atomic_fetch_add( &wrong, 1 );
            t->counts[page] = ++count;
            at[0] = count;
            at[511] = value( count );
        }
        if (t->pause) usleep( t->pause );
    }
    return NULL;
}

static void *churn( void *arg )
{
    uint64_t seed = 1234567;

    (void)arg;
    while (!stop)
    {
        size_t size = (next( &seed ) % 64 + 1) * PIECE, i;
        char *ptr;

        pthread_mutex_lock( &lock );
        ptr = mmap( NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0 );
        pthread_mutex_unlock( &lock );
        for (i = 0; i < size; i += 4096) *(size_t *)(ptr + i) = i ^ size;
        usleep( 20000 );
        for (i = 0; i < size; i += 4096) if (*(size_t *)(ptr + i) != (i ^ size)) atomic_fetch_add( &wrong, 1 );
        pthread_mutex_lock( &lock );
        munmap( ptr, size );
        pthread_mutex_unlock( &lock );
    }
    return NULL;
}

static size_t field( const char *name )
{
    static char text[1024];
    char path[512], *at;
    int count;
    FILE *f;

    snprintf( path, sizeof(path), "%s/state-%u", getenv( "GAMEDECK_KEEP" ), (unsigned int)getpid() );
    if (!(f = fopen( path, "r" ))) return 0;
    count = fread( text, 1, sizeof(text) - 1, f );
    fclose( f );
    text[count] = 0;
    return (at = strstr( text, name )) ? strtoull( at + strlen( name ), NULL, 10 ) : 0;
}

static size_t taken( int compressed )
{
    size_t all = 0, value;
    char line[256];
    FILE *f = fopen( "/proc/self/smaps_rollup", "r" );

    while (fgets( line, sizeof(line), f ))
        if (sscanf( line, "Private_Dirty: %zu", &value ) == 1 || (compressed && sscanf( line, "SwapPss: %zu", &value ) == 1)) all += value;
    fclose( f );
    return all;
}

static void kept_code( const char *folder )
{
    char name[256];
    size_t size = 5 * PIECE + 8192, i;
    unsigned char *data = malloc( size ), *map;
    struct kept_code *one, *two;
    int fd;

    for (i = 0; i < size / 8; i++) ((uint64_t *)data)[i] = value( i );
    snprintf( name, sizeof(name), "%s/program", folder );
    fd = open( name, O_RDWR | O_CREAT | O_TRUNC, 0600 );
    if (write( fd, data, size ) != (ssize_t)size) return;
    one = kept_code_open( fd, 512, size, 0 );
    two = kept_code_open( fd, 512, size, 0 );
    check( "code to share has a place", one && two );
    if (!one || !two) return;
    check( "nothing is there at first", !kept_code_map( one, 0, PIECE ));
    check( "it takes a piece", kept_code_put( one, 5, data + 5 * PIECE, 8192 ) && kept_code_put( one, 1, data + PIECE, PIECE ));
    map = kept_code_map( two, 5, 8192 );
    check( "another one finds it", map && !memcmp( map, data + 5 * PIECE, 8192 ));
    check( "but not its neighbour", !kept_code_map( two, 4, PIECE ) && !kept_code_known( two, 4 ));
    kept_code_relocated( two, 4 );
    kept_code_relocated( two, 5 );
    check( "it knows what was used", kept_code_known( one, 5 ) == KEPT_HERE && kept_code_known( one, 4 ) == KEPT_ELSEWHERE );
    check( "it takes what follows", kept_code_put( one, 0, data, PIECE ) && kept_code_put( two, 4, data + 4 * PIECE, PIECE ));
    map = kept_code_map( two, 0, 2 * PIECE );
    check( "and gives several at once", map && !memcmp( map, data, 2 * PIECE ) && kept_code_map( one, 4, PIECE + 8192 ));
    check( "but only if all are there", !kept_code_map( two, 0, 3 * PIECE ));
    {
        struct kept_code *moved = kept_code_open( fd, 512, size, 0x10000 );
        check( "what was moved elsewhere is kept apart", moved && !kept_code_known( moved, 1 ));
        kept_code_close( moved );
    }
    kept_code_close( two );
    kept_code_close( one );
    /* as if the phone had gone off while writing */
    snprintf( name, sizeof(name), "find %s -name '*-*' -type f -size +300k -exec sh -c 'printf x | dd of=\"$1\" bs=1 seek=70000 conv=notrunc 2> /dev/null' _ {} \\;", folder );
    if (system( name )) return;
    keeper_test_boot++;
    one = kept_code_open( fd, 512, size, 0 );
    check( "what was not written whole is not taken", !kept_code_map( one, 1, PIECE ) && !kept_code_known( one, 1 ));
    check( "it can be written anew", kept_code_put( one, 1, data + PIECE, PIECE ) &&
           (map = kept_code_map( one, 1, PIECE )) && !memcmp( map, data + PIECE, PIECE ));
    check( "the rest is", (map = kept_code_map( one, 5, 8192 )) && !memcmp( map, data + 5 * PIECE, 8192 ));
}

/* Stands still for a while, as when the app stops a game that nobody sees. */
static void stand_still( int seconds )
{
    const pid_t self = getpid(), helper = fork();

    if (!helper)
    {
        kill( self, SIGSTOP );
        sleep( seconds );
        kill( self, SIGCONT );
        _exit( 0 );
    }
    waitpid( helper, NULL, 0 );
}

/* How much of some memory is there, without looking at the memory itself. */
static size_t there( const char *start, size_t size )
{
    uint64_t page;
    size_t i, count = 0;
    int fd = open( "/proc/self/pagemap", O_RDONLY );

    for (i = 0; i < size / 4096; i++)
        if (pread( fd, &page, 8, ((uintptr_t)start / 4096 + i) * 8 ) == 8) count += page >> 63;
    close( fd );
    return count * 4;
}

/* With no room left to compress into: what was never tried out and what is partly compressed have to
 * go to the disk all the same, and what is in use has to stay right. */
static int crowded_run( int seconds )
{
    enum { LIES = 64, PARTLY = 32, BUSY = 16 };
    struct toucher busy[2];
    pthread_t threads[2];
    char *lies, *partly, *used;
    size_t n, page, bad = 0;
    int i;

    lies = take( LIES, PROT_READ | PROT_WRITE );
    partly = take( PARTLY, PROT_READ | PROT_WRITE );
    used = take( BUSY, PROT_READ | PROT_WRITE );
    for (n = 0; n < LIES * MB / 8; n++) ((uint64_t *)lies)[n] = value( n );
    for (n = 0; n < PARTLY * MB / 8; n++) ((uint64_t *)partly)[n] = value( n + 3 );
    /* twelve of the sixteen pages of each piece */
    for (page = 0; page < PARTLY * MB / PIECE; page++) madvise( partly + page * PIECE, 12 * 4096, 21 /* MADV_PAGEOUT */ );
    for (i = 0; i < 2; i++) busy[i] = (struct toucher){ used, BUSY * MB / 4096, i, 2, 500, NULL };
    busy[0].counts = busy[1].counts = calloc( busy[0].pages, 4 );
    for (n = 0; n < busy[0].pages; n++) { ((uint64_t *)(used + n * 4096))[511] = value( 0 ); ((uint64_t *)(used + n * 4096))[256] = n; }

    keeper_test_crowded = 1;
    keeper_start();
    for (i = 0; i < 2; i++) pthread_create( &threads[i], NULL, touch, &busy[i] );
    sleep( seconds );
    printf( "       on the disk %zu MB, written %zu MB\n", field( "disk " ) >> 10, field( "wrote " ) >> 10 );
    check( "what only lies there is on the disk, partly compressed or not", field( "disk " ) > (LIES + PARTLY - 8) * 1024 );
    check( "what is in use is not written over and over", field( "wrote " ) < (LIES + PARTLY + 10 * BUSY) * 1024 );
    stop = 1;
    for (i = 0; i < 2; i++) pthread_join( threads[i], NULL );
    for (n = 0; n < LIES * MB / 8; n++) bad += ((uint64_t *)lies)[n] != value( n );
    for (n = 0; n < PARTLY * MB / 8; n++) bad += ((uint64_t *)partly)[n] != value( n + 3 );
    check( "nothing was lost", !bad && !wrong );
    printf( "%d failed\n", failures );
    return failures != 0;
}

static unsigned int since( const struct timespec *from )
{
    struct timespec to;

    clock_gettime( CLOCK_MONOTONIC, &to );
    return (to.tv_sec - from->tv_sec) * 1000 + (to.tv_nsec - from->tv_nsec) / 1000000;
}

enum { READS, TAKES, READS_LITTLE, TAKES_LITTLE, REFUSED, SPARED };

/* A thread of a program that loads, and the longest it was held at once. */
struct loader { const char *name; int how, once; unsigned int longest, calls; };

static void *load( void *arg )
{
    struct loader *l = arg;

    prctl( PR_SET_NAME, l->name, 0, 0, 0 );
    refused = l->how == REFUSED;
    if (l->how == SPARED) keeper_spare();
    do
    {
        struct timespec from;
        unsigned int took;

        clock_gettime( CLOCK_MONOTONIC, &from );
        if (l->how == TAKES) keeper_take( MB );
        else if (l->how == TAKES_LITTLE) keeper_take( PIECE );
        else keeper_read( -1, NULL, 0, l->how == READS_LITTLE ? 4096 : PIECE );
        took = since( &from );
        if (took > l->longest) l->longest = took;
        l->calls++;
        usleep( 1000 );
    } while (!l->once && !stop);
    return NULL;
}

static unsigned int held_for( const char *name, int how )
{
    struct loader l = { name, how, 1, 0, 0 };
    pthread_t thread;

    pthread_create( &thread, NULL, load, &l );
    pthread_join( thread, NULL );
    return l.longest;
}

/* Memory is short and nothing can be given up: who loads is held back, but not for long, others not
 * at all, and soon nobody is, as it is in vain. */
static int paced_run(void)
{
    struct loader loaders[3] = { { "loader one", READS, 0, 0, 0 }, { "loader two", READS, 0, 0, 0 }, { "loader three", TAKES, 0, 0, 0 } };
    pthread_t threads[3];
    struct timespec from;
    char path[512], text[1024] = "";
    FILE *f;
    int i;

    keeper_test_crowded = 1;
    keeper_start();
    sleep( 1 );
    clock_gettime( CLOCK_MONOTONIC, &from );
    keeper_read( -1, NULL, 0, PIECE );
    keeper_take( MB );
    check( "the main thread is not held back", since( &from ) < 50 );
    check( "nor one that others wait for", held_for( "busy", REFUSED ) < 50 );
    check( "nor one of the sound", held_for( "FMOD mixer thre", READS ) < 50 );
    check( "nor one that draws", held_for( "UnityGfxDeviceW", TAKES ) < 50 );
    check( "nor one that talks over the network", held_for( "worker", SPARED ) < 50 );
    check( "nor who reads little", held_for( "worker", READS_LITTLE ) < 50 );
    check( "nor who takes little", held_for( "worker", TAKES_LITTLE ) < 50 );
    for (i = 0; i < 3; i++) pthread_create( &threads[i], NULL, load, &loaders[i] );
    sleep( 5 );
    stop = 1;
    for (i = 0; i < 3; i++) pthread_join( threads[i], NULL );
    for (i = 0; i < 3; i++)
    {
        printf( "       %s: %u calls, %u ms at most\n", loaders[i].name, loaders[i].calls, loaders[i].longest );
        check( "who loads is held back, and not for long", loaders[i].longest >= 50 && loaders[i].longest < 400 );
    }
    /* about thirty calls wait in three seconds, thousands go through in the other two */
    check( "nobody is held once that was in vain", held_for( "worker", READS ) < 50 && loaders[0].calls > 500 );
    check( "which is counted", field( "paced_gave " ) == 1 );
    check( "so is the waiting", field( "paced_read " ) > 1000 && field( "paced_take " ) > 500 && field( "paced_times " ) > 20 );
    snprintf( path, sizeof(path), "%s/state-%u", getenv( "GAMEDECK_KEEP" ), (unsigned int)getpid() );
    if ((f = fopen( path, "r" )))
    {
        text[fread( text, 1, sizeof(text) - 1, f )] = 0;
        fclose( f );
    }
    check( "and who waited", strstr( text, "by:loader_three " ) != NULL );
    printf( "%d failed\n", failures );
    return failures != 0;
}

/* Memory that lies in the file from the start holds what is written, and gives the disk back. */
static void try_backed(void)
{
    const size_t size = 8 * MB;
    char *memory = mmap( NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0 );
    size_t i;
    int good = 1;

    check( "large memory goes into the file", memory != MAP_FAILED && keeper_back( memory, size ) == 1 );
    for (i = 0; i < size; i += 4096) if (memory[i]) good = 0;
    check( "and is zeros at first", good );
    for (i = 0; i < size; i += 4096) memory[i] = (char)(i / 4096 + 1);
    msync( memory, size, MS_SYNC );
    madvise( memory, size, MADV_DONTNEED );
    for (i = 0; i < size; i += 4096) if (memory[i] != (char)(i / 4096 + 1)) good = 0;
    check( "and holds what is written to it", good );
    keeper_unback( memory, size / 2 );
    keeper_punch();
    for (i = 0; i < size; i += 4096) if (memory[i] != (i < size / 2 ? 0 : (char)(i / 4096 + 1))) good = 0;
    check( "and lets go of what is given up, and of no more", good );
    keeper_unback( memory + size / 2 + MB, MB );
    keeper_punch();
    for (i = 0; i < size; i += 4096)
        if (memory[i] != (i < size / 2 || (i >= size / 2 + MB && i < size / 2 + 2 * MB) ? 0 : (char)(i / 4096 + 1))) good = 0;
    check( "and of the middle of a stretch", good );
    keeper_unback( memory, size );
    keeper_punch();
    for (i = 0; i < size; i += 4096) if (memory[i]) good = 0;
    check( "and in the end of all of it", good );
    munmap( memory, size );
    check( "small memory stays as it is", !keeper_back( memory, 4096 ) );
}

int main( int argc, char **argv )
{
    struct sigaction action = { .sa_sigaction = fault, .sa_flags = SA_SIGINFO };
    pthread_mutexattr_t attr;
    pthread_t threads[8];
    struct toucher some[2], many[2];
    int seconds = argc > 1 ? atoi( argv[1] ) : 40, count = 0, i;
    char *never, *sometimes, *often, *empty, *code;
    size_t before, after, n, bad = 0;

    kept_code( getenv( "GAMEDECK_KEEP_CODE" ));
    pthread_mutexattr_init( &attr );
    pthread_mutexattr_settype( &attr, PTHREAD_MUTEX_RECURSIVE );
    pthread_mutex_init( &lock, &attr );
    sigaction( SIGSEGV, &action, NULL );
    if (argc > 2 && !strcmp( argv[2], "crowded" )) return crowded_run( seconds );
    if (argc > 2 && !strcmp( argv[2], "paced" )) return paced_run();
    if (argc > 2 && !strcmp( argv[2], "backed" ))
    {
        keeper_start();
        try_backed();
        return failures != 0;
    }

    never = take( NEVER, PROT_READ | PROT_WRITE );
    for (n = 0; n < NEVER * MB / 8; n++) ((uint64_t *)never)[n] = value( n );
    empty = take( EMPTY, PROT_READ | PROT_WRITE );
    memset( empty, 0, EMPTY * MB );
    code = take( CODE, PROT_READ | PROT_WRITE | PROT_EXEC );
    for (n = 0; n < CODE * MB / 8; n++) ((uint64_t *)code)[n] = value( n + 7 );
#ifdef __aarch64__
    ((uint32_t *)code)[0] = 0x52800540;  /* mov w0, #42 */
    ((uint32_t *)code)[1] = 0xD65F03C0;  /* ret */
#else
    memcpy( code, "\xB8\x2A\x00\x00\x00\xC3", 6 );
#endif
    __builtin___clear_cache( code, code + 8 );
    sometimes = take( SOMETIMES, PROT_READ | PROT_WRITE );
    often = take( OFTEN, PROT_READ | PROT_WRITE );
    for (i = 0; i < 2; i++)
    {
        some[i] = (struct toucher){ sometimes, SOMETIMES * MB / 4096, i, 2, 60000, NULL };
        many[i] = (struct toucher){ often, OFTEN * MB / 4096, i, 2, 500, NULL };
    }
    some[0].counts = some[1].counts = calloc( some[0].pages, 4 );
    many[0].counts = many[1].counts = calloc( many[0].pages, 4 );
    for (n = 0; n < some[0].pages; n++) { ((uint64_t *)(sometimes + n * 4096))[511] = value( 0 ); ((uint64_t *)(sometimes + n * 4096))[256] = n; }
    for (n = 0; n < many[0].pages; n++) { ((uint64_t *)(often + n * 4096))[511] = value( 0 ); ((uint64_t *)(often + n * 4096))[256] = n; }

    before = taken( 1 );
    keeper_start();
    for (i = 0; i < 2; i++)
    {
        pthread_create( &threads[count++], NULL, touch, &some[i] );
        pthread_create( &threads[count++], NULL, touch, &many[i] );
    }
    pthread_create( &threads[count++], NULL, churn, NULL );
    for (i = 0; i < seconds; i++)
    {
        sleep( 1 );
        /* closed for a while and opened again, it is what it was */
        if (i == 15 || i == 25)
        {
            pthread_mutex_lock( &lock );
            mprotect( never + 8 * MB, 8 * MB, i == 15 ? PROT_NONE : PROT_READ | PROT_WRITE );
            pthread_mutex_unlock( &lock );
        }
        if (i % 5 == 4)
            printf( "       %2d s: %zu MB, on the disk %zu MB, may write %zu MB, %lu faults waited\n", i + 1, taken( 1 ) >> 10,
                    field( "disk " ) >> 10, field( "left " ) >> 10, (unsigned long)waited );
    }
    after = taken( 1 );
    printf( "       %zu MB before, %zu MB after, %zu MB on the disk\n", before >> 10, after >> 10, field( "disk " ) >> 10 );
    check( "less than half of the memory is left", after * 2 < before );
    check( "what nobody looks at is on the disk", field( "disk " ) > (NEVER - 16) * 1024 );
    /* more than once would wear the disk out */
    check( "it is not written over and over", field( "wrote " ) < 2 * (NEVER + SOMETIMES + CODE) * 1024 );
    check( "moved code runs", ((int (*)(void))code)() == 42 );
    stop = 1;
    for (i = 0; i < count; i++) pthread_join( threads[i], NULL );

    /* what was in use until now would be written for the first time meanwhile */
    pthread_mutex_lock( &lock );
    munmap( sometimes, SOMETIMES * MB );
    munmap( often, OFTEN * MB );
    known[3].size = known[4].size = 0;
    pthread_mutex_unlock( &lock );
    sleep( 1 );
    /* a word in every fourth piece: only its page is written again */
    before = field( "wrote " );
    for (n = 0; n < NEVER * MB / 8; n += 4 * PIECE / 8) ((uint64_t *)never)[n + 512] ^= 1;
    sleep( 8 );
    after = field( "wrote " ) - before;
    printf( "       %zu KB written again\n", after );
    check( "only what has changed is written again", after >= NEVER * 16 / 4 && after < NEVER * 1024 / 4 / 3 );
    for (n = 0; n < NEVER * MB / 8; n += 4 * PIECE / 8) ((uint64_t *)never)[n + 512] ^= 1;
    for (n = 0; n < NEVER * MB / 8; n++) bad += ((uint64_t *)never)[n] != value( n );
    for (n = 1; n < CODE * MB / 8; n++) bad += ((uint64_t *)code)[n] != value( n + 7 );
    for (n = 0; n < EMPTY * MB / 8; n++) bad += ((uint64_t *)empty)[n] != 0;
    printf( "       %zu words changed, %lu pages were wrong\n", bad, (unsigned long)wrong );
    check( "nothing was lost", !bad && !wrong );

    /* freed memory frees its place */
    pthread_mutex_lock( &lock );
    munmap( never, NEVER * MB );
    known[0].size = 0;
    pthread_mutex_unlock( &lock );
    sleep( 5 );
    check( "freed memory leaves the disk", field( "disk " ) < (SOMETIMES + CODE + OFTEN + EMPTY) * 1024 );

    gamedeck_rest_asked++;
    for (i = 0; i < 100 && !field( "rests " ); i++) usleep( 100000 );
    after = taken( 0 );  /* what is in use may stay compressed */
    printf( "       %zu MB once all was put away\n", after >> 10 );
    check( "everything goes when asked for", field( "rests " ) == 1 && after < 40 * 1024 );

    /* what a program that was stopped had in memory is there again before it asks */
    often = take( OFTEN, PROT_READ | PROT_WRITE );
    for (n = 0; n < OFTEN * MB / 8; n++) ((uint64_t *)often)[n] = value( n );
    for (i = 0; i < 40; i++)
    {
        for (n = 0; n < OFTEN * MB / 8; n += 512) bad += ((volatile uint64_t *)often)[n] != value( n );
        usleep( 25000 );
    }
    gamedeck_rest_asked++;
    for (i = 0; i < 100 && field( "rests " ) < 2; i++) usleep( 100000 );
    before = there( often, OFTEN * MB );
    stand_still( 4 );
    sleep( 1 );
    after = there( often, OFTEN * MB );
    printf( "       of %d MB in use %zu MB were there when it was stopped, %zu MB when it went on\n", OFTEN, before >> 10, after >> 10 );
    check( "what it had is brought back", before < OFTEN * 1024 / 2 && after > OFTEN * 1024 * 3 / 4 );
    for (n = 0; n < OFTEN * MB / 8; n++) bad += ((uint64_t *)often)[n] != value( n );
    check( "and is what it was", !bad );
    printf( "%d failed\n", failures );
    return failures != 0;
}
