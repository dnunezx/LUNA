// LUNA options screen extracted from gui.c.
#include "ui/options_menu.h"
#include "ui/language.h"
#include "ui/view_internal.h"
#include "ui/ui.h"
#include "ui/game_options.h"
#include "ui/file_manager.h"
#include "opl_devices.h"
#include "ui/pad.h"
#include "ui/view_state.h"
#include "options.h"
#include "devices/devices.h"
#include "vmc_create.h"
#include "storage.h"
#include "cheat_storage.h"
#include "ui/cube_menu.h"
#include "ui/options_reveal.h"
#include "ui/texture_budget.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <libpad.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef enum {
  GAME_HUB = -1,
  GAME_MEMORY_CARDS,
  GAME_CORE,
  GAME_COMPATIBILITY,
  GAME_VIDEO,
  GAME_CHEATS,
  GAME_LAUNCH,
  GAME_SECTION_COUNT,
  GAME_VIDEO_OUT,
  GAME_DISCS
} GameSection;

typedef struct {
  char label[160], value[160], description[320];
} OptionsWorkspaceRow;

typedef struct {
  Target *target;
  ArgumentList *titleArguments;
  LunaGameOptions gameOptions;
  int logoSetting;
  int coreSetting;
  int titleArgumentsChanged;
  int argumentsSaved;
  LunaCheatSettings cheats;
  LunaCheatFile cheatFile;
  int cheatLoadResult;
  char cheatStatus[192];
  char cheatPath[PATH_MAX + 1];
  int saveError;
  const char *saveErrorLabel;
  char vmcStatus[192];
#ifdef LUNA_ENABLE_PSXCORE
  LunaPsxVmcSettings ps1Cards;
  int ps1CardsReady;
  char ps1SetName[64], ps1SlotStatus[2][32];
#endif
  GameSection gameSection;
  int selectedGameHubRow;
  int selectedGameRow;
  int workspaceRows[GAME_DISCS + 1];
  int workspaceFirst[GAME_DISCS + 1];
  uint32_t savedAt;
  const LunaOptionsScene *scene;
  LunaOptionsReveal transition;
  LunaCubePageFocus pageFocus;
  GSTEXTURE titleLogo;
  int describedRow;
  OptionsWorkspaceRow workspaceRow;
  char workspaceHelp[320];
  int result;
} OptionsMenuState;

static int uiArgumentListLoop(OptionsMenuState *state);

#ifdef LUNA_ENABLE_PSXCORE
static void loadPs1Cards(OptionsMenuState *state) {
  const char *error = uiPs1VmcLoad(state->target, &state->ps1Cards);
  state->ps1CardsReady = error == NULL;
  snprintf(state->vmcStatus, sizeof(state->vmcStatus), "%s", error ? error : "");
  if (error) {
    snprintf(state->ps1SetName, sizeof(state->ps1SetName), "%s", "Unavailable");
    for (int slot = 0; slot < 2; ++slot)
      snprintf(state->ps1SlotStatus[slot], sizeof(state->ps1SlotStatus[slot]), "%s", "Unavailable");
  } else uiPs1VmcDescribe(&state->ps1Cards, state->ps1SetName, state->ps1SlotStatus);
}
#endif

static const char *const gameRowLabels[LUNA_GAME_ROW_COUNT] = {
    "Fast Disc Reads", "Synchronous Disc Reads",
    "Unhook System Calls", "Dual-Layer DVD Emulation",
    "Buffer Overrun Fix", "Advanced Launch Settings",
    "VMC slot 1", "VMC slot 2",
    "Video output", "Field flipping",
    "PlayStation 2 Boot Logo", "Game core",
    "Accurate reads", "Synchronous reads", "Unhook syscalls",
    "Skip videos", "Emulate DVD-DL", "Disable IGR", "Disable IGR",
    "Video output", "Field flipping", "Code validation", "HDTV fix"};

static const char *const gameRowDescriptions[LUNA_GAME_ROW_COUNT] = {
    "Let Neutrino read game data faster.",
    "Wait for each disc read to finish before continuing.",
    "Leave system calls unhooked for games that require it.",
    "Make a single-layer image behave like a dual-layer DVD.",
    "Give the game extra memory to prevent buffer overruns.",
    "Turn launch settings on or off for this game, including inherited settings.",
    "Assign an existing OPL card image from this drive's VMC folder.",
    "Assign an existing OPL card image to the second slot.",
    "Open video output modes for the selected game core.",
    "Choose field flipping for a forced video mode.",
    "Choose Inherit to use the library's PS2 logo setting.",
    "Inherit or override the default core for this game.",
    "Use OPL's accurate disc-read behavior.",
    "Use OPL's synchronous disc-read method.",
    "Leave EE system calls unhooked in OPL.",
    "Skip PSS and Bink videos in OPL.",
    "Emulate a dual-layer DVD in OPL.",
    "Disable OPL's in-game reset for this title.",
    "Disable Neutrino's in-game return for this title.",
    "Open video output modes for the selected game core.",
    "Emulate field flipping when OPL forces a video output mode.",
    "Helps with non-boot/black-screen issues. Off by default.",
    "Send low-resolution gameplay as 480i (NTSC) or 576i (PAL) for TVs and HDMI adapters. Off by default."};

static const char *const gameSectionLabels[GAME_SECTION_COUNT] = {
    "Virtual Memory Cards", "Game Core", "Compatibility", "Video", "Cheats", "Launch"};
static const LunaGameRow gameSectionRows[GAME_SECTION_COUNT][5] = {
    {LUNA_GAME_VMC_SLOT1, LUNA_GAME_VMC_SLOT2},
    {LUNA_GAME_CORE},
    {LUNA_GAME_FAST_READS, LUNA_GAME_SYNC_READS,
     LUNA_GAME_UNHOOK_SYSCALLS, LUNA_GAME_DVD_DL,
     LUNA_GAME_BUFFER_OVERRUN},
    {LUNA_GAME_VIDEO_MODE, LUNA_GAME_FIELD_FLIP},
    {0},
    {LUNA_GAME_PS2_LOGO, LUNA_GAME_LAUNCH_ARGUMENTS}};
static const LunaGameRow oplCompatRows[LUNA_OPL_COMPAT_COUNT] = {
    LUNA_GAME_OPL_ACCURATE_READS, LUNA_GAME_OPL_SYNC_READS,
    LUNA_GAME_OPL_UNHOOK_SYSCALLS, LUNA_GAME_OPL_SKIP_VIDEOS,
    LUNA_GAME_OPL_DVD_DL, LUNA_GAME_OPL_DISABLE_IGR};
static const LunaGameRow neutrinoCompatRows[LUNA_NEUTRINO_COMPAT_ROW_COUNT] = {
    LUNA_GAME_FAST_READS, LUNA_GAME_SYNC_READS,
    LUNA_GAME_UNHOOK_SYSCALLS, LUNA_GAME_DVD_DL,
    LUNA_GAME_BUFFER_OVERRUN, LUNA_GAME_NEUTRINO_DISABLE_IGR};
static const int gameSectionRowCounts[GAME_SECTION_COUNT] = {4, 1, 6, 2, 3, 2};

static int gameUsesOpl(const OptionsMenuState *state) {
  return lunaOplDevice(state->target->device->mode) != NULL && state->gameOptions.oplCore;
}

static int gameSectionRowCount(const OptionsMenuState *state, GameSection section) {
  if (section == GAME_VIDEO_OUT)
    return lunaGameVideoModeCount(gameUsesOpl(state));
  if (section == GAME_COMPATIBILITY)
    return gameUsesOpl(state) ? LUNA_OPL_COMPAT_COUNT :
                               LUNA_NEUTRINO_COMPAT_ROW_COUNT;
  return gameSectionRowCounts[section];
}

static LunaGameRow gameSectionRow(const OptionsMenuState *state,
                                  GameSection section, int row) {
  if (section == GAME_VIDEO && gameUsesOpl(state))
    return row == 0 ? LUNA_GAME_OPL_VIDEO_MODE : LUNA_GAME_OPL_FIELD_FLIP;
  if (section == GAME_COMPATIBILITY)
    return gameUsesOpl(state) ? oplCompatRows[row] : neutrinoCompatRows[row];
  return gameSectionRows[section][row];
}


static void presentOptionsFrame(void) {
  gsKit_queue_exec(gsGlobal);
  gsKit_finish();
  gsKit_sync_flip(gsGlobal);
  usleep(1000);
}

static int gameVMCEnabled(ArgumentList *arguments) {
  const char *const names[] = {"mc0", "mc1"};
  for (int slot = 0; slot < 2; slot++) {
    Argument *card = getArgument(arguments, names[slot]);
    if (card != NULL && !card->isDisabled && card->value != NULL &&
        card->value[0] != '\0')
      return 1;
  }
  return 0;
}

static int gameLaunchEnabled(const OptionsMenuState *state) {
  int enabled = 0;
  for (Argument *argument = state->titleArguments->first;
       argument != NULL; argument = argument->next) {
    const char *name = argument->arg;
    if (!strcmp(name, "logo")) {
      // Inherit is the default; either explicit logo choice is a title override.
      enabled += !argument->isGlobal;
    } else if (strcmp(name, "gc") &&
               strcmp(name, "gsm") && strcmp(name, "mc0") &&
               strcmp(name, "mc1") && strcmp(name, "luna_neutrino_disable_igr") &&
               strcmp(name, "luna_opl_compat") && strcmp(name, "luna_opl_gsm") &&
               strcmp(name, "luna_opl_field_flip") && strcmp(name, "luna_core") &&
               strcmp(name, "luna_ps1_code_validation") && strcmp(name, "luna_ps1_hdtv_fix") &&
               strcmp(name, "luna_ps1_start_disc")) {
      // Include custom launch settings, even if disabled for this game.
      enabled += !argument->isDisabled || !argument->isGlobal;
    }
  }
  return enabled;
}

static const char *gamePS2LogoValue(const OptionsMenuState *state) {
  Argument *logo = getArgument(state->titleArguments, "logo");
  if (logo == NULL || logo->isGlobal)
    return state->logoSetting ? lunaText("Inherit (On)") : lunaText("Inherit (Off)");
  return state->gameOptions.ps2Logo ? lunaText("Override (On)") : lunaText("Override (Off)");
}

static void reloadGameCheats(OptionsMenuState *state, int reconcile) {
  lunaCheatFileFree(&state->cheatFile);
  state->cheatLoadResult = lunaCheatsLoad(state->target, &state->cheatFile,
      state->cheatPath, sizeof(state->cheatPath), state->cheatStatus, sizeof(state->cheatStatus));
  if (state->cheatLoadResult) return;
  int removed = 0;
  for (int i = 0; reconcile && i < state->cheats.count;) {
    int found = 0;
    for (int e = 0; e < state->cheatFile.entryCount; e++)
      if (!state->cheatFile.entries[e].required &&
          state->cheatFile.entries[e].id == state->cheats.ids[i]) found = 1;
    if (found) i++;
    else {
      lunaCheatToggle(&state->cheats, state->cheats.ids[i]);
      removed++;
    }
  }
  if (removed) {
    snprintf(state->cheatStatus, sizeof(state->cheatStatus),
             lunaText("%d changed or missing selections cleared."), removed);
  } else {
    snprintf(state->cheatStatus, sizeof(state->cheatStatus),
             lunaText("%d entries from CHT/%s.cht"), state->cheatFile.entryCount, state->target->id);
  }
}

static int handleGameInput(OptionsMenuState *state, int input);
#include "options_workspace.inc"

// The cube controller owns category selection and Back.
static int editGameInput(OptionsMenuState *state, int input) {
  if (state->gameSection == GAME_HUB)
    return 0;
  // Navigate the same rows the current page describes, including dynamic
  // cheat lists and virtual card assignments. Only value choices cycle.
  if(input&(PAD_UP|PAD_DOWN)) {
    int last=owRowCount(state,state->gameSection)-1;
    if(input&PAD_UP) {
      if(state->selectedGameRow>0)state->selectedGameRow--;
    } else if(state->selectedGameRow<last)state->selectedGameRow++;
    return 0;
  }
  if (state->target->platform == TARGET_PS1) {
    if (state->gameSection == GAME_DISCS) {
      if(!state->selectedGameRow && (input & (PAD_CROSS|PAD_LEFT|PAD_RIGHT))) {
        unsigned count=state->target->discs?state->target->discs->count:1;
        int disc=state->gameOptions.ps1StartDisc;
        if(count)disc=(disc+(input&PAD_LEFT?(int)count-1:1))%(int)count;
        if(count && lunaGameOptionsSetPs1Disc(&state->gameOptions,state->titleArguments,disc)) {
          state->titleArgumentsChanged=1;state->vmcStatus[0]=0;
        }
      }
#ifdef LUNA_ENABLE_PSXCORE
      else if(state->selectedGameRow && (input & PAD_CROSS)) {
        int result=uiPs1DiscManage(state->target);
        if(result==STORAGE_UI_REFRESH)return result;
      }
#endif
      return 0;
    }
    if (state->gameSection == GAME_COMPATIBILITY || state->gameSection == GAME_VIDEO) {
      if ((input & (PAD_CROSS | PAD_LEFT | PAD_RIGHT)) &&
          lunaGameOptionsChange(&state->gameOptions, state->titleArguments,
                                state->gameSection == GAME_VIDEO ? LUNA_GAME_PS1_HDTV_FIX :
                                    LUNA_GAME_PS1_CODE_VALIDATION, 1)) {
        state->titleArgumentsChanged = 1;
        state->saveError = 0;
        state->vmcStatus[0] = 0;
      }
      return 0;
    }
#ifdef LUNA_ENABLE_PSXCORE
    if (!state->ps1CardsReady && (input & PAD_CROSS) &&
        uiPs1VmcRetry(state->target, state->vmcStatus)) loadPs1Cards(state);
#endif
    return 0;
  }

  if (state->gameSection == GAME_CHEATS) {
    if (input & PAD_CROSS) {
      int row = state->selectedGameRow;
      if (row == 0 && (!state->cheatLoadResult || state->cheats.enabled)) {
        state->cheats.enabled = !state->cheats.enabled;
      } else if (row == 1 && state->cheats.count && uiConfirmClearCheats(state->target->name)) {
        state->cheats.count = 0;
      } else if (row == 2) reloadGameCheats(state, 1);
      else if (row >= 3 && !state->cheatFile.entries[row - 3].required) {
        lunaCheatToggle(&state->cheats, state->cheatFile.entries[row - 3].id);
      }
    }
    return 0;
  }
  if (state->gameSection == GAME_VIDEO_OUT) {
    // The inactive core stays visible, but only Game Core can activate it.
    if (input & PAD_CROSS) {
      int current = gameUsesOpl(state) ? state->gameOptions.oplVideoMode :
                                        state->gameOptions.videoMode;
      int mode = current == state->selectedGameRow ? 0 : state->selectedGameRow;
      if (lunaGameOptionsSetVideoMode(&state->gameOptions, state->titleArguments,
                                     gameUsesOpl(state), mode))
        state->titleArgumentsChanged = 1;
    }
    return 0;
  }
  if (state->gameSection == GAME_MEMORY_CARDS && (input & PAD_CROSS)) {
    if (state->selectedGameRow == 2) {
      if(uiVmcPs2Policy(state->target,state->titleArguments,&state->gameOptions)) {
        state->titleArgumentsChanged=1;state->saveError=0;
        snprintf(state->vmcStatus,sizeof(state->vmcStatus),"%s",lunaText("Card selection updated."));
      }
      return 0;
    }
    if (state->selectedGameRow == 3) {
      if (gameVMCEnabled(state->titleArguments)) {
        if (lunaGameOptionsSetVMCPair(&state->gameOptions,state->titleArguments,"","")) {
          state->titleArgumentsChanged = 1;
          state->selectedGameRow = 0;
          snprintf(state->vmcStatus, sizeof(state->vmcStatus),
                   lunaText("Virtual cards disabled."));
        } else {
          snprintf(state->vmcStatus, sizeof(state->vmcStatus),
                   lunaText("Could not disable virtual cards."));
        }
      }
      return 0;
    }
  }
  if (state->gameSection == GAME_MEMORY_CARDS && state->selectedGameRow >= 2)
    return 0;
  if (state->gameSection == GAME_MEMORY_CARDS &&
      (input & (PAD_LEFT | PAD_RIGHT)))
    return 0;
  LunaGameRow selectedRow = gameSectionRow(state, state->gameSection,
                                            state->selectedGameRow);
  if ((selectedRow == LUNA_GAME_VIDEO_MODE || selectedRow == LUNA_GAME_OPL_VIDEO_MODE) &&
      (input & PAD_CROSS)) {
    state->gameSection = GAME_VIDEO_OUT;
    int mode = gameUsesOpl(state) ? state->gameOptions.oplVideoMode :
                                   state->gameOptions.videoMode;
    state->selectedGameRow = mode > 0 ? mode : 0;
  } else if ((selectedRow == LUNA_GAME_VMC_SLOT1 || selectedRow == LUNA_GAME_VMC_SLOT2) &&
      (input & PAD_CROSS)) {
    int slot = selectedRow - LUNA_GAME_VMC_SLOT1;
    if (uiVmcPs2Slot(state->target, state->titleArguments, &state->gameOptions, slot)) {
      state->titleArgumentsChanged = 1;
      snprintf(state->vmcStatus, sizeof(state->vmcStatus),
               lunaText("Card selection updated."));
    }
  } else if (selectedRow == LUNA_GAME_LAUNCH_ARGUMENTS && (input & PAD_CROSS)) {
    if (uiArgumentListLoop(state)) {
      state->titleArgumentsChanged = 0;
      state->argumentsSaved = 1;
    }
    lunaGameOptionsRead(&state->gameOptions, state->titleArguments);
  } else if (input & (PAD_CROSS | PAD_LEFT | PAD_RIGHT)) {
    int direction = (input & PAD_LEFT) ? -1 : 1;
    int changed = selectedRow == LUNA_GAME_CORE ?
        (lunaOplDevice(state->target->device->mode) != NULL &&
         lunaGameOptionsCycleCore(&state->gameOptions, state->titleArguments,
                                  state->coreSetting, direction)) :
        selectedRow == LUNA_GAME_PS2_LOGO ?
        lunaGameOptionsCyclePS2Logo(&state->gameOptions,
                                    state->titleArguments,
                                    state->logoSetting, direction) :
        lunaGameOptionsChange(&state->gameOptions, state->titleArguments,
                              selectedRow, direction);
    if (changed)
      state->titleArgumentsChanged = 1;
  }
  return 0;
}

// Snapshot only editable values; navigation and canceled dialogs never write.
static ArgumentList *copyOptionsArguments(const ArgumentList *source) {
  ArgumentList *copy = calloc(1, sizeof(*copy));
  if (!copy) return NULL;
  for (const Argument *arg = source->first; arg; arg = arg->next) {
    Argument *item = insertArgument(copy, arg->arg, arg->value);
    if (!item) { freeArgumentList(copy); return NULL; }
    item->isDisabled = arg->isDisabled;
    item->isGlobal = arg->isGlobal;
  }
  return copy;
}

static int sameOptionsArguments(const ArgumentList *a, const ArgumentList *b) {
  const Argument *left = a->first, *right = b->first;
  for (; left && right; left = left->next, right = right->next) {
    if (left->isDisabled != right->isDisabled || left->isGlobal != right->isGlobal ||
        !!left->arg != !!right->arg || !!left->value != !!right->value ||
        (left->arg && strcmp(left->arg, right->arg)) ||
        (left->value && strcmp(left->value, right->value))) return 0;
  }
  return !left && !right;
}

static int handleGameInput(OptionsMenuState *state, int input) {
  GameSection section = state->gameSection;
  int row = state->selectedGameRow;
  int confirm = input & PAD_CROSS;
  if ((input & (PAD_UP | PAD_DOWN)) || !(input & (PAD_CROSS | PAD_LEFT | PAD_RIGHT)))
    return editGameInput(state, input);
  if (!confirm && (section == GAME_CHEATS || section == GAME_MEMORY_CARDS || section == GAME_VIDEO_OUT))
    return 0;
  // Managing discs and opening the PS2 video picker do not edit launch arguments.
  if ((section == GAME_DISCS && row) ||
      (section == GAME_VIDEO && state->target->platform == TARGET_PS2 && !row && confirm))
    return editGameInput(state, input);

  int changed = 0, result = 0;
  const char *error = NULL;
  if (section == GAME_CHEATS) {
    // Only the enabled flag, count and selected IDs belong to this edit.
    size_t bytes = offsetof(LunaCheatSettings, ids) +
                   state->cheats.count * sizeof(state->cheats.ids[0]);
    void *before = malloc(bytes);
    if (!before) goto noMemory;
    memcpy(before, &state->cheats, bytes);
    editGameInput(state, input);
    changed = memcmp(before, &state->cheats, bytes) != 0;
    if (changed) result = lunaCheatsSaveSettings(state->target, &state->cheats);
    if (result) {
      memcpy(&state->cheats, before, bytes);
      error = lunaText("Could not save cheat selections");
    }
    free(before);
#ifdef LUNA_ENABLE_PSXCORE
  } else if (section == GAME_MEMORY_CARDS && state->target->platform == TARGET_PS1) {
    if (!state->ps1CardsReady) return editGameInput(state, input);
    if (row == 3) {
      uiPs1VmcManage(&state->ps1Cards, -1);
    } else {
      LunaPsxVmcSettings *before = malloc(sizeof(*before));
      if (!before) goto noMemory;
      *before = state->ps1Cards;
      int selected;
      if (row == 0) selected = uiPs1VmcPolicy(state->target, &state->ps1Cards);
      else if (row == 4) selected = uiPs1VmcSlot1Source(state->target, &state->ps1Cards);
      else selected = uiPs1VmcSlot(state->target, &state->ps1Cards, row - 1);
      if (selected) {
        state->saveError = 0;
        snprintf(state->vmcStatus, sizeof(state->vmcStatus), "%s", "Card selection updated.");
      }
      changed = memcmp(before, &state->ps1Cards, sizeof(*before)) != 0;
      if (changed) error = lunaPsxVmcSave(&state->ps1Cards);
      if (error) {
        state->ps1Cards = *before;
        state->vmcStatus[0] = 0;
        result = -EIO;
      }
      free(before);
    }
    // Manage can change card contents even when the assignment stays the same.
    uiPs1VmcDescribe(&state->ps1Cards, state->ps1SetName, state->ps1SlotStatus);
#endif
  } else {
    ArgumentList *before = copyOptionsArguments(state->titleArguments);
    if (!before) goto noMemory;
    state->argumentsSaved = 0;
    editGameInput(state, input);
    changed = !sameOptionsArguments(before, state->titleArguments);
    if (changed && !state->argumentsSaved)
      result = state->titleArgumentsChanged ?
          updateTitleLaunchArguments(state->target, state->titleArguments) : -EIO;
    if (result) {
      freeArgumentList(state->titleArguments);
      state->titleArguments = before;
      lunaGameOptionsRead(&state->gameOptions, state->titleArguments);
      state->vmcStatus[0] = 0;
      error = lunaText("Could not save game settings");
    } else freeArgumentList(before);
    state->titleArgumentsChanged = 0;
  }
  if (changed) {
    state->saveError = result;
    state->saveErrorLabel = error;
    if (!result) state->savedAt = uiNowMs();
  }
  return 0;

noMemory:
  state->saveError = -ENOMEM;
  state->saveErrorLabel = lunaText("Not enough memory to change settings");
  return 0;
}

// Runs settings for the selected game.
// Disc management can request a library refresh.
int uiTitleOptionsLoop(Target *target, const LunaOptionsScene *scene) {
  int res = 0;
  OptionsMenuState state = {
      .target = target,
      .gameSection = GAME_HUB,
      .scene = scene};

  // Load arguments from config files
  state.titleArguments = target->platform == TARGET_PS1 ? calloc(1,sizeof(ArgumentList)) :
                                                        loadLaunchArgumentLists(state.target);
  if (!state.titleArguments ||
      (target->platform == TARGET_PS1 && getTitleLaunchArguments(state.titleArguments, target))) {
    freeArgumentList(state.titleArguments);
    uiGameLaunchError(lunaText("Cannot read game settings."));
    return 0;
  }
  state.logoSetting = state.titleArguments->defaultLogo;
  state.coreSetting = state.titleArguments->defaultOpl;
  lunaGameOptionsRead(&state.gameOptions, state.titleArguments);
  if (target->platform != TARGET_PS1 &&
      lunaCheatsLoadForTitle(target, &state.cheats, state.titleArguments->cheatSettingsAbsent)) {
    state.saveError = 1;
    state.saveErrorLabel = lunaText("Could not read cheat settings. Change a cheat option to reset.");
  }
  loadGameTitleLogoArt(target, &state.titleLogo);
  uiFileManagerSetPageSection("Game Options");
  uiFileManagerSetBackdrop(optionsWorkspaceBackdrop, &state);
  lunaOptionsRevealStart(&state.transition, 1, uiNowMs());
  optionsCubeLoop(&state);
  res=state.result;
  // A nested action can leave the hub directly; restore the library on return.
  if (res >= 0 && state.transition.position > 0) {
    lunaOptionsRevealStart(&state.transition, 0, uiNowMs());
    int done;
    do {
      gsKit_clear(gsGlobal, BGColor);
      gsKit_TexManager_nextFrame(gsGlobal);
      gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
      done = optionsCubeBackground(&state, 1);
      gsKit_set_test(gsGlobal, GS_ZTEST_ON);
      presentOptionsFrame();
    } while (!done);
  }
  uiFileManagerSetBackdrop(NULL, NULL);
  uiFileManagerSetPageSection(NULL);
  releaseGridTexture(&state.titleLogo);
  freeArgumentList(state.titleArguments);
  lunaCheatFileFree(&state.cheatFile);
  return res;
}

static Argument *optionsArgumentAt(ArgumentList *arguments,int row) {
  Argument *argument=arguments->first;
  while(argument && row-->0)argument=argument->next;
  return argument;
}
static const char *optionsArgumentLabel(void *context,int row) {
  OptionsMenuState *state=context;
  Argument *argument=optionsArgumentAt(state->titleArguments,row);
  if(!argument)return "";
  const char *value=argument->value?argument->value:"";
  snprintf(state->workspaceRow.label,sizeof(state->workspaceRow.label),"%s%s%s%s",
      argument->isGlobal?"[Global] ":"",argument->arg,value[0]?": ":"",value);
  return state->workspaceRow.label;
}
static const char *optionsArgumentValue(void *context,int row) {
  OptionsMenuState *state=context;
  Argument *argument=optionsArgumentAt(state->titleArguments,row);
  return argument && !argument->isDisabled?"On":"Off";
}

// LUNA's advanced view of the merged game and global launch arguments.
// Returns whether any edits were saved here.
static int uiArgumentListLoop(OptionsMenuState *state) {
  Target *target=state->target;
  ArgumentList *titleArguments=state->titleArguments;
  int selectedArgIdx = 0;
  const char *saveError = NULL;
  int changed = 0;
  Argument *curArgument = titleArguments->first;
  LunaCubePageFocus focus={.selected=-1};
  int previous=pollInput(),frames=0;
  while (1) {
    LunaCubePage page={.title=gameRowLabels[LUNA_GAME_LAUNCH_ARGUMENTS],.sectionTitle="Game Options",
        .subtitle=target->name,.count=titleArguments->total,
        .label=optionsArgumentLabel,.value=optionsArgumentValue,.context=state,
        .status=saveError?saveError:"[Global] uses the library setting",
        .libraryFooter=1};
    uiCubeHubPageDraw(&page,selectedArgIdx,&focus);
    uiCubeOptionsFooterDraw("Change",1);
    gsKit_set_test(gsGlobal, GS_ZTEST_ON);
    presentOptionsFrame();

    int held=pollInput(),input=held&~previous;previous=held;
    focus.repeated=uiMenuRepeatInput(held,input,&frames,gsGlobal->Mode==GS_MODE_PAL?50:60);
    input|=focus.repeated;
    if (input & (PAD_CIRCLE | PAD_TRIANGLE)) return changed;
    if (!curArgument)
      continue;
    if (input & (PAD_UP | PAD_DOWN)) saveError = NULL;
    if (input & (PAD_CROSS | PAD_CIRCLE)) {
      if (target->platform == TARGET_PS2 && STORAGE_SETTINGS.mmceMode == MMCE_SHARED &&
          curArgument->isDisabled && isPS2FileCard(curArgument)) {
        saveError = UI_PS2_VMC_SHARED_HELP;
        continue;
      }
      int oldDisabled = curArgument->isDisabled;
      int oldGlobal = curArgument->isGlobal;
      curArgument->isDisabled = !curArgument->isDisabled;
      if (curArgument->isDisabled)
        curArgument->isGlobal = 0;
      saveError = updateTitleLaunchArguments(target, titleArguments) ? "Could not save game settings" : NULL;
      if (saveError) {
        curArgument->isDisabled = oldDisabled;
        curArgument->isGlobal = oldGlobal;
      } else changed = 1;
    } else if ((input & PAD_UP) && curArgument->prev) {
      selectedArgIdx--;
      curArgument = curArgument->prev;
    } else if ((input & PAD_DOWN) && curArgument->next) {
      selectedArgIdx++;
      curArgument = curArgument->next;
    }
  }
}
