#ifndef LUNA_CHEAT_STORAGE_H
#define LUNA_CHEAT_STORAGE_H
#include "cheats.h"
#include "target.h"
#define LUNA_CHEAT_SETTINGS_FORMAT "cheats-%s.cfg"
// Paths use the game's metadata device, including the mounted HDL/PFS root.
int lunaCheatsLoad(Target *target, LunaCheatFile *file, char *path, size_t pathSize,
                   char *error, size_t size);
int lunaCheatsLoadSettings(Target *target, LunaCheatSettings *settings);
int lunaCheatsLoadForTitle(Target *target, LunaCheatSettings *settings, int settingsAbsent);
int lunaCheatsSaveSettings(Target *target, const LunaCheatSettings *settings);
// NULL settings means load saved choices. Disabled cheats never open a .cht.
int lunaCheatsPrepare(Target *target, const LunaCheatSettings *settings,
                      char **payload, char *error, size_t size);
// A complete title scan may already have checked both saved settings filenames.
int lunaCheatsPrepareForLaunch(Target *target, const LunaCheatSettings *settings,
                               int settingsAbsent, char **payload, char *error, size_t size);
#endif
