/* See keeper.c. */
#ifndef GAMEDECK_KEEPER_H
#define GAMEDECK_KEEPER_H

#include <stddef.h>
#include <stdint.h>

/* Starts the thread, if the app has named a folder for what is put away. */
extern void keeper_start(void);
/* Whether a fault at an address may be from a piece that is being moved. */
extern int keeper_moves( const void *addr );
/* A program has read this much of a file into its memory. */
extern void keeper_read( const void *buffer, uint64_t offset, size_t size );

/* What Wine does for it: takes the lock if all of the range is the program's plain memory. */
extern int keeper_hold( void *addr, size_t size, int *prot );
extern void keeper_let_go(void);

struct kept_code;
extern struct kept_code *kept_code_open( int source, int64_t offset, size_t size );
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
