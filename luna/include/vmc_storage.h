#ifndef LUNA_VMC_STORAGE_H
#define LUNA_VMC_STORAGE_H
#include <stdint.h>

enum { LUNA_VMC_PS1 = 1, LUNA_VMC_PS2 = 2 };
#define LUNA_VMC_PATH 512
typedef struct { uint32_t bytes; } LunaVmcInfo;
typedef void (*LunaVmcProgress)(unsigned percent);
/* Files remain local to the frontend. No runtime or core patching. */
const char *lunaVmcInspect(const char *path, int platform, LunaVmcInfo *info);
/* A replacement may be pending even when the main card name is absent. */
const char *lunaVmcCheckReplacement(const char *path);
const char *lunaVmcReady(const char *path, int platform);
const char *lunaVmcCopy(const char *source, const char *destination, int platform, LunaVmcProgress progress);
const char *lunaVmcBackup(const char *path, int platform, char out[LUNA_VMC_PATH], LunaVmcProgress progress);
const char *lunaVmcReplace(const char *path, const char *source, int platform, LunaVmcProgress progress);
/* A successful call gives the caller one private, verified working file.
 * Discard only that path, after confirming the original card is unchanged.
 * A failed publish can leave the private name or recovery files, never
 * remove the latter here. */
const char *lunaVmcCopyDraft(const char *source, const char *card, char out[LUNA_VMC_PATH],
                             int platform, LunaVmcProgress progress);
void lunaVmcDiscardDraft(const char *card, const char *draft);
/* Consumes a verified same-directory save draft after a successful backup. */
const char *lunaVmcPublishDraft(const char *path, const char *draft, int platform);
/* Recovery snapshots every candidate, including invalid ones, before mutation. */
const char *lunaVmcRecover(const char *path, const char *suffix, int platform, LunaVmcProgress progress);
const char *lunaVmcCreate(const char *path, int platform, LunaVmcProgress progress);
const char *lunaVmcEnsure(const char *path, int platform, LunaVmcProgress progress);
// The single-card candidates precede the PS1-specific entries, starting at .prev.
enum { LUNA_VMC_PREV = 4, LUNA_VMC_SUFFIX_COUNT = 9 };
extern const char *const lunaVmcRecoverySuffixes[LUNA_VMC_SUFFIX_COUNT];
#endif
