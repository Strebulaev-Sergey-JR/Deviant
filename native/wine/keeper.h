/* See keeper.c. */
#ifndef GAMEDECK_KEEPER_H
#define GAMEDECK_KEEPER_H

#include <stddef.h>
#include <stdint.h>

/* Starts the thread, if the app has named a folder for what is put away. */
extern void keeper_start(void);
/* Whether a fault at an address may be from a piece that is being moved. */
extern int keeper_moves( const void *addr );
/* A program has read this much of the file [fd] into its memory, from [offset] on. */
extern void keeper_read( int fd, const void *buffer, uint64_t offset, size_t size );
/* A program is about to take this much memory. Both may hold the thread back for a moment, so
 * neither is called with a lock held. */
extern void keeper_take( size_t size );
/* Puts memory of a file in the place of fresh private memory that may be read and written, if the app
 * asked for that: 1 done, 0 left as it is, -1 lost. Its content is zeros either way. */
extern int keeper_back( void *addr, size_t size );
/* The program has given these up. What the file holds of them is cut out by and by, or by the second. */
extern void keeper_punch(void);
extern void keeper_unback( const void *addr, size_t size );
/* The calling thread does what must never be held back. */
extern void keeper_spare(void);

/* What Wine does for it: takes the lock if all of the range is the program's plain memory. */
extern int keeper_hold( void *addr, size_t size, int *prot );
extern void keeper_let_go(void);
/* Whether the calling thread may be held back: not one that others wait for. */
extern int keeper_may_wait(void);

struct kept_code;
/* [delta]: 0 for what needs no change, else how far the relocated pieces were moved. */
extern struct kept_code *kept_code_open( int source, int64_t offset, size_t size, uint64_t delta );
extern void kept_code_close( struct kept_code *code );
/* What is known of a piece of 64 KB: that somebody used it, and whether it is there or was relocated
 * and so only is in the program's own file. */
enum { KEPT_HERE = 1, KEPT_ELSEWHERE = 2 };
extern int kept_code_known( struct kept_code *code, size_t index );
extern void kept_code_relocated( struct kept_code *code, size_t index );
/* One piece, or several that follow one another. */
extern void *kept_code_map( struct kept_code *code, size_t index, size_t size );
extern int kept_code_put( struct kept_code *code, size_t index, const void *data, size_t size );

#endif
