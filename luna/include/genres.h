// Original LUNA code: Danny Nunez (dnunezx) 2026
#ifndef LUNA_GENRES_H
#define LUNA_GENRES_H
#include "target.h"
#include <stdint.h>
#define LUNA_GENRE_DEFAULTS 12
#define LUNA_GENRE_NAME_BYTES 49
#define LUNA_GENRE_UNASSIGNED (-3)
// Genre membership belongs to the metadata drive, using stable playlist keys.
int lunaGenresLoad(TargetList *library);
void lunaGenresClose(void);
const char *lunaGenreName(int genre);
uint32_t lunaGenreMask(const Target *target);
int lunaGenreSet(Target *target, uint32_t mask);
#endif
