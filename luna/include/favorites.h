// Original LUNA code: Danny Nunez (dnunezx) 2026
#ifndef LUNA_FAVORITES_H
#define LUNA_FAVORITES_H

#include "target.h"
#include <stddef.h>
#include <stdint.h>

int loadFavoriteFlags(TargetList *titles, uint8_t *flags, size_t flagCount);
// Keep the edit on success or FAVORITES_STAGED. Roll back on error.
// -EAGAIN means the saved list could not be verified.
enum { FAVORITES_STAGED = 1 };
int saveFavoriteFlags(TargetList *titles, const uint8_t *flags, size_t flagCount,
                      Target *selectedTitle);
// Filter indexes differ from canonical Target.idx. Updates allocate nothing.
int setFavoriteTarget(TargetList *favorites, Target *source, int enabled);

#endif
