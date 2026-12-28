#ifndef LUNA_ROCKET_FAVORITES_H
#define LUNA_ROCKET_FAVORITES_H

#include "target.h"

#define ROCKET_FAVORITE_ARG "-rocket-favorite="

void rocketFavoritesConfigure(const char *directory);
Target *rocketFindFavorite(TargetList *titles, const char *selection);

// Snapshot the Favorites list for export and artwork preparation. The worker
// never borrows targets or accesses the renderer. A user edit must also be
// published on exit if the library was never idle long enough.
int rocketFavoritesQueue(const TargetList *favorites, int edited);
void rocketFavoritesService(uint32_t now);
void rocketFavoritesPause(void);
void rocketFavoritesStop(void);

#endif
