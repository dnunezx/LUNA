#ifndef LUNA_APPS_H
#define LUNA_APPS_H
#include <limits.h>
#include <stddef.h>
#define LUNA_APP_LIMIT 128
#define LUNA_APP_NAME 128
#define LUNA_APP_ARGUMENT 128
typedef struct {
  char name[LUNA_APP_NAME+1],elf[PATH_MAX+1],argument[LUNA_APP_ARGUMENT+1];
} LunaApp;
typedef struct { int count,hasConfig,saveError,checkStage; LunaApp items[LUNA_APP_LIMIT]; } LunaApps;
typedef struct {
  volatile int cancelled;
  // Zero is untested, -1 is unavailable, and positive values are unit + 1.
  signed char wildcardUnits[LUNA_APP_LIMIT];
} LunaAppDiscovery;
void lunaAppsConfigure(const char *directory);
int lunaAppsLoad(LunaApps *apps,const LunaAppDiscovery *discovery);
int lunaAppsSave(LunaApps *apps);
// Only discovery appends to the working list. Saving is a separate UI action.
typedef enum { APP_SCAN_TITLES, APP_SCAN_CARD_ROOT, APP_SCAN_APPS, APP_SCAN_ELFS } LunaAppScanMode;
int lunaAppsScan(LunaApps *apps,const char *directory,LunaAppScanMode mode,LunaAppDiscovery *discovery);
// Import OPL's Name=device:/path.elf list. Returns 1 for a readable list, 0 if
// unavailable, or a negative allocation/cancellation error.
int lunaAppsImportOPL(LunaApps *apps,const char *path,LunaAppDiscovery *discovery);
int lunaAppsAdd(LunaApps *apps,const char *path,const char *name);
int lunaAppsResolve(const char *path,char *result,size_t size);
int lunaAppsStorePath(const char *path,char *result,size_t size);
void lunaAppSuggestName(const char *path,char *name,size_t size);
#endif
