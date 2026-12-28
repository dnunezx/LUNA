#ifndef LUNA_PSX_STORAGE_H
#define LUNA_PSX_STORAGE_H

#include <string.h>

// Include the colon, leaving the absolute path (including /OPL on __common).
// Only accept volumes that can be mounted by LUNA and reopened by PSXCore.
static inline unsigned lunaPsxRootLength(const char *path) {
    if (!path) return 0;
    if (!strncmp(path, "mass", 4) && path[4] >= '0' && path[4] <= '9' && path[5] == ':') return 6;
    if (!strncmp(path, "mmce", 4) && (path[4] == '0' || path[4] == '1') && path[5] == ':') return 6;
    if (!strncmp(path, "pfs0:", 5)) return 5;
    if (!strncmp(path, "udpfs0:", 7)) return 7;
    return 0;
}

#endif
