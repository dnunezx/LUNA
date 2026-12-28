#ifndef LUNA_OPL_ATA_H
#define LUNA_OPL_ATA_H

#include "neutrino.h"
#define OPL_COMPAT_DISABLE_IGR 0x0020

// Returns on a preflight failure; a successful launch does not return.
int launchOplTitle(Target *target, ArgumentList *arguments, const char *cheatPayload,
                 LaunchProgressCallback progress, void *userdata);

#endif
