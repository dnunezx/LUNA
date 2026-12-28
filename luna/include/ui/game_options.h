#ifndef LUNA_UI_GAME_OPTIONS_H
#define LUNA_UI_GAME_OPTIONS_H

#include "options.h"
#include <stdint.h>

#define LUNA_GAME_COMPAT_COUNT 5
#define LUNA_NEUTRINO_COMPAT_ROW_COUNT 6
#define LUNA_OPL_COMPAT_COUNT 6
#define LUNA_NEUTRINO_VIDEO_MODE_COUNT 6
#define LUNA_OPL_VIDEO_MODE_COUNT 30

typedef enum {
  LUNA_GAME_FAST_READS,
  LUNA_GAME_SYNC_READS,
  LUNA_GAME_UNHOOK_SYSCALLS,
  LUNA_GAME_DVD_DL,
  LUNA_GAME_BUFFER_OVERRUN,
  LUNA_GAME_LAUNCH_ARGUMENTS,
  LUNA_GAME_VMC_SLOT1,
  LUNA_GAME_VMC_SLOT2,
  LUNA_GAME_VIDEO_MODE,
  LUNA_GAME_FIELD_FLIP,
  LUNA_GAME_PS2_LOGO,
  LUNA_GAME_CORE,
  LUNA_GAME_OPL_ACCURATE_READS,
  LUNA_GAME_OPL_SYNC_READS,
  LUNA_GAME_OPL_UNHOOK_SYSCALLS,
  LUNA_GAME_OPL_SKIP_VIDEOS,
  LUNA_GAME_OPL_DVD_DL,
  LUNA_GAME_OPL_DISABLE_IGR,
  LUNA_GAME_NEUTRINO_DISABLE_IGR,
  LUNA_GAME_OPL_VIDEO_MODE,
  LUNA_GAME_OPL_FIELD_FLIP,
  LUNA_GAME_PS1_CODE_VALIDATION,
  LUNA_GAME_PS1_HDTV_FIX,
  LUNA_GAME_ROW_COUNT
} LunaGameRow;

typedef struct {
  uint8_t compat;
  uint8_t oplCompat;
  uint8_t vmcEnabled;
  int videoMode; // 0 = default, 1..5 = forced modes, -1 = unrecognized value
  int fieldFlip; // 0 = off, 1..3 = field flipping modes
  int oplVideoMode; // 0 = off, 1..29 = pinned OPL GSM preset + 1
  int oplFieldFlip;
  int ps2Logo;
  int neutrinoIgrDisabled;
  int oplCore;
  int coreInherited;
  int ps1CodeValidation;
  int ps1HdtvFix;
  int ps1StartDisc; // Zero based; -1 preserves an invalid saved value for repair.
  char vmcSlotLabel[2][25];
} LunaGameOptions;

void lunaGameOptionsReadPs1(LunaGameOptions *options, ArgumentList *arguments);
void lunaGameOptionsRead(LunaGameOptions *options, ArgumentList *arguments);
int lunaGameOptionsSetPs1Disc(LunaGameOptions *options, ArgumentList *arguments, int disc);
uint8_t lunaGetOplCompatMask(ArgumentList *arguments);
int lunaGameVideoModeCount(int opl);
const char *lunaGameVideoModeLabel(int opl, int mode);
int lunaGameOptionsSetVideoMode(LunaGameOptions *options,
                               ArgumentList *arguments, int opl, int mode);
// Returns 1 when an option changed, 0 otherwise. Launch arguments use a separate page.
int lunaGameOptionsChange(LunaGameOptions *options, ArgumentList *arguments,
                          LunaGameRow row, int direction);
// Cycles Inherit, the opposite of the Global default, and an explicit match.
int lunaGameOptionsCyclePS2Logo(LunaGameOptions *options,
                                ArgumentList *arguments,
                                int globalEnabled, int direction);
int lunaGameOptionsCycleCore(LunaGameOptions *options,
                             ArgumentList *arguments,
                             int globalOpl, int direction);
int lunaGameOptionsSetVMC(LunaGameOptions *options, ArgumentList *arguments,
                          int slot, const char *path);
int lunaGameOptionsSetVMCPair(LunaGameOptions *options, ArgumentList *arguments,
                             const char *first, const char *second);
const char *lunaGameOptionsValue(const LunaGameOptions *options, LunaGameRow row);
// Applies the library default without replacing a title-specific logo choice.
int lunaApplyGlobalPS2Logo(ArgumentList *arguments, int enabled);
int lunaApplyGlobalGameCore(ArgumentList *arguments, int opl);

#endif
