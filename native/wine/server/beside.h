/* What runs beside a game: which programs those are, and where they may run meanwhile. */

#ifndef __WINE_SERVER_BESIDE_H
#define __WINE_SERVER_BESIDE_H

#include <sched.h>

enum program
{
    PROGRAM_OTHER,  /* neither: not known yet, or both the game and the player wait for it */
    PROGRAM_BESIDE, /* Steam and the services of Windows */
    PROGRAM_GAME,
};

/* What a program is, by the whole path of its file. */
extern enum program program_kind( const unsigned short *path, unsigned int length );

/* The cores for what runs beside a game, by the speeds of all; none if there is nothing to choose. */
extern int slow_cores( const unsigned long *speeds, int count, cpu_set_t *slow );

/* The same of this phone. */
extern const cpu_set_t *slow_cores_here(void);

#endif
