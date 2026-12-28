// LUNA 2026
#ifndef _NEUTRINO_H_
#define _NEUTRINO_H_

#include "devices/init.h"
#include "options.h"
#include "target.h"
#include <stddef.h>

typedef enum {
  LAUNCH_STAGE_PREPARING = 0,
  LAUNCH_STAGE_SYNCING,
  LAUNCH_STAGE_STARTING,
} LaunchStage;

typedef void (*LaunchProgressCallback)(LaunchStage stage, void *userdata);

// Attempts to find neutrino.elf at current path or one of fallback paths
int findNeutrinoELF(char *cwdPath);
// Launches target, passing arguments to Neutrino.
// Expects arguments to be initialized
void launchTitle(Target *target, ArgumentList *arguments);
// Payload is prepared before the UI closes its pad and library scene.
// The progress callback must not block or delay launch.
void launchTitleWithCheatProgress(Target *target, ArgumentList *arguments,
                                  const char *payload,
                                  LaunchProgressCallback progress, void *userdata);
const char *sharedLaunchProblem(Target *target, ArgumentList *arguments);
int launchTitleArgumentsFit(Target *target, ArgumentList *arguments, const char *payload);
// Mutually exclusive launchers share the resident argument buffer.
void *lunaElfLaunchWorkspace(size_t bytes);

#endif
