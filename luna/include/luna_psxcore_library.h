// Original LUNA PS1 library metadata reader, 2026.
#ifndef LUNA_PSXCORE_LIBRARY_H
#define LUNA_PSXCORE_LIBRARY_H
#include <stddef.h>
#include "psxcore_cue.h"
// Keep ioError alive through np_cue_close. The caller owns cue storage.
const char *lunaPsxCueOpen(NpCue *cue, const char *path, const char **ioError);
// Structural disc validation and bounded SYSTEM.CNF metadata for artwork only.
// PSXCore independently measures and validates the selected disc at launch.
const char *lunaPsxDiscInfo(const char *path, char titleID[12]);
#endif
