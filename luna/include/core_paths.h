// Original LUNA code: Danny Nunez (dnunezx) 2026
#ifndef LUNA_CORE_PATHS_H
#define LUNA_CORE_PATHS_H

#include <stddef.h>

typedef enum {
  LUNA_CORE_NEUTRINO,
  LUNA_CORE_OPL,
  LUNA_CORE_PSXCORE,
  LUNA_CORE_COUNT
} LunaCore;

#define LUNA_INSTALL_ERROR "LUNA installation incomplete.\nReinstall the full APP_LUNA folder."

// Resolve paths relative to LUNA. Each loader opens its files at launch.
const char *lunaCoresConfigure(const char *directory);
const char *lunaCoresConfigureBoot(const char *bootPath, const char *cwd);
const char *lunaLauncherDirectory(void);
const char *lunaCoreEntryPath(LunaCore core);
int lunaCorePath(char *out, size_t capacity, LunaCore core, const char *filename);

#endif
