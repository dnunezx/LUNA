// LUNA 2026
#include "common.h"
#include "apps.h"
#include "display.h"
#include "ui/display_menu.h"
#include "devices/devices.h"
#include "devices/init.h"
#include "devices/title_id.h"
#include "forwarder.h"
#include "igr_return.h"
#include "neutrino.h"
#include "options.h"
#include "quick_play.h"
#include "rocket_favorites.h"
#include "rocket_quick_play.h"
#include "target.h"
#include "storage.h"
#include "ui/ui.h"
#include "ui/language.h"
#include "ui/ambient.h"
#include "ui/art_cache.h"
#include "ui/file_manager.h"
#include "ui/pad.h"
#include "ui/view_state.h"
#include <ctype.h>
#include <debug.h>
#include <errno.h>
#include <kernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Launcher options
LauncherOptions LAUNCHER_OPTIONS = {.returnPath = "hdd"};
static int commandLineIgrPath;
// Options file name relative to CWD
static const char optionsFile[] = "luna.yaml";
static const char rootFallbackPath[] = "/luna/luna.yaml";

// Supported options
#define OPTION_VMODE "video"
#define OPTION_MODE "mode"
#define OPTION_UDPFS_IP "udpfs_ip"
#define OPTION_IMAGE "dvd"
#define OPTION_NO_INIT "noinit"
#define OPTION_RETURN_PATH "return_path"

// ATA and HDL retain their existing scan behavior. Other library sources
// require an explicit mode entry in the options file.
#define LUNA_LIBRARY_DEFAULT_MODES (MODE_ATA | MODE_HDL)
#define LUNA_LIBRARY_OPT_IN_MODES (MODE_USB | MODE_MX4SIO | MODE_MMCE | MODE_ILINK | MODE_UDPFS)
static ModeType configuredLibraryModes = MODE_NONE;

#ifndef GIT_VERSION
#define GIT_VERSION "v-0.0.0-unknown"
#endif

// Does a quick init for options given in argv
int argInit(const char *bootPath);
// Initializes modules, LUNA configuration, Neutrino path and device map
int init(char *elfPath);
char *resolveRootDevice(char *argv0);
// Loads LUNA launcher options
int loadOptions(char *cwdPath);
// Attempts to parse argv into LAUNCHER_OPTIONS
void parseArgv(int argc, char *argv[]);
// Parses argv[0] for mode postfix
ModeType parseFilename(const char *path);
// Tries to load IPCONFIG.DAT from memory card
int parseIPConfig(void);

// Resolve once per library entry so the soundtrack, covers and selection agree.
static Target *startupTarget(TargetList *titles) {
  char path[PATH_MAX + 1];
  if (titles->first && !getLastLaunchedTitle(path, sizeof(path))) {
    for (Target *t = titles->first; t; t = t->next) {
      int offset = getRelativePathIdx(t->fullPath);
      if (!strcmp(path, t->fullPath + (offset < 0 ? 0 : offset)))
        return t;
    }
  }
  return titles->first;
}

// A successful RePlay replaces LUNA. Every return to the library discards
// the PS2-only candidates so normal startup can prepare both platforms.
static int tryReplay(int *splashStopped) {
  RocketQuickPlay replay;
  if (quickPlayReadSelection(&replay)) return 0;
  const char *problem = storageConfigProblem();
  if (problem) {
    uiSplashError("%s", lunaText(problem));
    return 0;
  }
  TargetList *candidates = storageScanForReplay();
  if (!candidates) return 0;
  Target *target = quickPlayFindTarget(candidates, &replay);
  ArgumentList *arguments = target ? loadLaunchArgumentLists(target) : NULL;
  int result = 0;
  if (target && !arguments) {
    uiSplashError("%s", lunaText("Cannot read game settings."));
  } else if (arguments && STORAGE_SETTINGS.mmceMode == MMCE_SHARED) {
    stopUISplashThread();
    *splashStopped = 1;
    initPad();
    result = uiLaunchTitleWithCheats(target, arguments, NULL);
    if (result >= 0) closePad(); // A failed handoff already closed the pad.
  } else if (arguments) {
    problem = uiVmcCheckPs2(target, arguments);
    if (problem) {
      uiSplashError("%s", lunaText(problem));
    } else {
      stopUISplashThread();
      *splashStopped = 1;
      launchTitle(target, arguments);
    }
  }
  if (arguments) freeArgumentList(arguments);
  freeTargetList(candidates);
  return result;
}

int main(int argc, char *argv[]) {
  const char *favoriteSelection = NULL;
  int replayBoot = 0;
  if (argc > 1 && argv[0][0] != '-') {
    replayBoot = !strcmp(argv[1], ROCKET_REPLAY_ARG);
    if (!strncmp(argv[1], ROCKET_FAVORITE_ARG, sizeof(ROCKET_FAVORITE_ARG) - 1))
      favoriteSelection = argv[1] + sizeof(ROCKET_FAVORITE_ARG) - 1;
  }
  int commandLineBoot = !favoriteSelection && !replayBoot &&
      ((argc > 0 && argv[0][0] == '-') || (argc > 1 && argv[1][0] == '-'));
  // Parse arguments
  if (commandLineBoot)
    parseArgv(argc, argv);

  int res;
  if (LAUNCHER_OPTIONS.image && ((LAUNCHER_OPTIONS.mode != MODE_NONE) && !(LAUNCHER_OPTIONS.mode & MODE_HDL))) {
    res = forwardBoot();
    init_scr();
    const char *problem = storageConfigProblem();
    if (problem)
      logString("\n\n%s\n", problem);
    else if (res == -EBADMSG)
      logString("\n\nCannot read game settings.\n");
    else
      logString("\n\nERROR: Failed to forward to Neutrino: %d\n", res);
    goto fail;
  }

  if ((res = uiInit())) {
    init_scr();
    logString("\n\nERROR: Failed to init UI: %d\n", res);
    goto fail;
  }

  // Start splash screen thread
  if ((res = startSplashScreen()) < 0) {
    init_scr();
    logString("\n\nERROR: Failed to start splash screen thread: %d\n", res);
    goto fail;
  }

  TargetList *titles;
  if (commandLineBoot)
    // If argv contains arguments, use them for init
    res = argInit(argv[0][0] == '-' ? NULL : argv[0]);
  else {
    LAUNCHER_OPTIONS.mode = parseFilename(argv[0]);
    res = init(argv[0]);
  }

  if (res)
    goto fail;

  Target animationTarget={0};
  for(int i=0;i<MAX_DEVICES;i++) {
    if(deviceModeMap[i].mountpoint && deviceModeMap[i].mode!=MODE_NONE && deviceModeMap[i].mode!=MODE_ALL) {
      animationTarget.device=&deviceModeMap[i];break;
    }
  }
  if(animationTarget.device) {
    LunaAppearance appearance;
    loadAppearance(&animationTarget,&appearance);
    lunaAnimationApply(&appearance.animations,uiNowMs());
  }

  int splashStopped = 0;
  if (favoriteSelection) {
    // Favorites may name either platform. Keep this list for UI fallback.
    titles = storageScanForLaunch();
    if (!titles) goto fail;
    Target *target = rocketFindFavorite(titles, favoriteSelection);
    if (target) {
      stopUISplashThread();
      splashStopped = 1;
      initPad();
      if (uiLaunchTitleWithCheats(target, NULL, NULL) < 0) goto fail;
      closePad();
    }
    if (sortTargetList(titles)) {
      freeTargetList(titles);
      goto fail;
    }
  } else {
    if (replayBoot && tryReplay(&splashStopped) < 0) goto fail;
    // A cancelled handoff stopped the splash. The recovery scan needs its
    // error display, but keep the original post-handoff library entry path.
    if (splashStopped && startSplashScreen() < 0) goto fail;
    titles = storageRefresh(NULL);
    if (splashStopped) stopUISplashThread();
    if (!titles) goto fail;
  }

  // Let the audio worker preempt long cover decodes in the UI thread.
  (void)ChangeThreadPriority(GetThreadId(), 0x20);

  int preparedCollectionIdx = -1;
  Target *initial = startupTarget(titles);
  UILibraryView startupView = UI_VIEW_CLASSIC;
  // Start the soundtrack as soon as the library drive is ready, while the
  // splash is still visible. Use the restored title for its audio preference.
  if (initial) {
    LunaAppearance startupAppearance;
    loadAppearance(initial, &startupAppearance);
    lunaAnimationApply(&startupAppearance.animations, uiNowMs());
    ambientStart(startupAppearance.ambientSound);

    startupView = loadStartupLibraryView(initial);
    uint32_t enabledViews = startupAppearance.enabledViews;
    if (!(enabledViews & (1U << startupView)))
      startupView = lunaNavNextView(startupView, enabledViews);
    if (!splashStopped && lunaNavIsCollection(startupView) &&
        loadLastGameMode(initial) == TARGET_ALL) {
      // Prepare the current cover and six upcoming games behind the splash.
      setCollectionArtForeground(1);
      preparedCollectionIdx = initial->idx;
      refreshCollectionCovers(titles, preparedCollectionIdx, -1);
      while (!collectionCoversReady(titles, preparedCollectionIdx)) {
        serviceCollectionEntryCovers(titles, preparedCollectionIdx);
        usleep(16000);
      }
    }
  }

  if (!splashStopped) stopUISplashThread();
  for (;;) {
    res = uiLoop(titles, initial, startupView, preparedCollectionIdx);
    if (res == LUNA_DISPLAY_UI_REFRESH) {
      if (uiDisplayApplyRequest()) { res = -1; break; }
    } else if (res == STORAGE_UI_REFRESH) {
      // uiLoop retained the display, stopped audio/art workers and closed input.
      if ((res = startSplashScreen()) < 0) {
        init_scr();
        logString("ERROR: Could not start storage scan screen: %d\n", res);
        goto fail;
      }
      TargetList *updated = storageRefresh(titles);
      if (updated) titles = updated;
      else uiSplashError(lunaText("Scan could not finish. Previous library kept.\n"));
      stopUISplashThread();
      if (titles->total) ambientStart(loadAmbientSoundEnabled(titles->first));
    } else {
      break;
    }
    // The remembered view still applies if the rescan dropped the selected game.
    int restoredView = -1;
    int restoredIdx = titles->total ? storageRestoreSelection(titles, &restoredView) : -1;
    initial = restoredIdx >= 0 ? getTargetByIdx(titles, restoredIdx) : startupTarget(titles);
    startupView = restoredView >= 0 ? (UILibraryView)restoredView :
                  initial ? loadStartupLibraryView(initial) : UI_VIEW_CLASSIC;
    preparedCollectionIdx = -1;
  }
  if (res) {
    init_scr();
    logString("\n\nERROR: UI loop failed: %d\n", res);
    goto fail;
  }
  freeTargetList(titles);
  syncDeviceMap();
  freeDeviceMapEntries(deviceModeMap);
  res = exitToBrowser();
  init_scr();
  logString("\n\nERROR: Could not return to the PS2 Browser: %d\nPlease restart the console.\n", res);
  // Do not retry the Browser handoff through the generic exit path.
  while (1) sleep(1);

fail:
  ambientStop();
  sleep(10);
  return 1;
}

// Initializes device map while logging errors
int initDevices() {
  // Device backends already perform bounded readiness probes. Do not add a
  // second, unconditional one-second splash delay before those probes begin.
  int res = initDeviceMap();
  if ((res < 0)) {
    uiSplashError(lunaText("Failed to initialize devices\n"));
    return -EIO;
  }
  return 0;
}

// Does a quick init for options given in argv
int argInit(const char *bootPath) {
  int res;
  char cwdPath[PATH_MAX + 1] = "";

  if ((res = initModules(LAUNCHER_OPTIONS.mode)) != 0)
    return res;

  getcwd(cwdPath, sizeof(cwdPath));
  storageConfigure(cwdPath, LAUNCHER_OPTIONS.mode & STORAGE_SUPPORTED,
                   LAUNCHER_OPTIONS.mode & MODE_BASIC, 0);

  // Initialize device map
  if (initDevices() < 0)
    return -EIO;

  lunaAppsConfigure(cwdPath);
  lunaDisplayConfigure(cwdPath);
  quickPlayConfigure(cwdPath);
  rocketFavoritesConfigure(cwdPath);
  ambientConfigure(bootPath, cwdPath);
  lunaIgrConfigure(cwdPath, commandLineIgrPath);

  // Search for neutrino.elf
  getcwd(cwdPath, PATH_MAX + 1);
  if (findNeutrinoELF(cwdPath)) {
    uiSplashError(lunaText("Couldn't find neutrino.elf\n"));
    return -ENOENT;
  }

  storageProtectRuntime(NEUTRINO_ELF_PATH);
  return 0;
}

// Initializes modules, LUNA configuration, Neutrino path and device map
int init(char *elfPath) {
  int initialModules = 0;
  if (elfPath) {
    // Guess root device
    elfPath = resolveRootDevice(elfPath);
    ambientConfigure(elfPath, ".");
    char *path = strrchr(elfPath, '/');
    if (path)
      *(++path) = '\0'; // Terminate the path at directory

    initialModules = LAUNCHER_OPTIONS.mode;

    // Try to load options
    if (loadOptions(elfPath)) {
      // Default to ATA and HDL library sources.
      LAUNCHER_OPTIONS.mode = LUNA_LIBRARY_DEFAULT_MODES | MODE_BASIC;
    }
    storageConfigure(elfPath,
        (LAUNCHER_OPTIONS.mode & LUNA_LIBRARY_DEFAULT_MODES) | configuredLibraryModes,
        initialModules, 1);
  }

  // Basic startup already loads MMCE. MX4SIO needs a clean driver setup.
  ModeType wanted = STORAGE_SETTINGS.enabled | initialModules | MODE_BASIC;
  ModeType failed = initStorageModules(wanted, (STORAGE_SETTINGS.enabled & MODE_MX4SIO) != 0);

  // Saved sources can override YAML defaults still present in the mode mask.
  // Match storageRefresh: probe enabled and boot-required drivers that loaded.
  ModeType loaded = LAUNCHER_OPTIONS.mode;
  LAUNCHER_OPTIONS.mode = wanted & ~failed;
  int res = initDevices();
  LAUNCHER_OPTIONS.mode = loaded;
  if (res < 0) {
    free(elfPath);
    return -EIO;
  }

  lunaAppsConfigure(elfPath);
  lunaDisplayConfigure(elfPath);
  quickPlayConfigure(elfPath);
  rocketFavoritesConfigure(elfPath);
  lunaIgrConfigure(elfPath, commandLineIgrPath);

  // Search for neutrino.elf
  res = findNeutrinoELF(elfPath);
  free(elfPath);
  if (res < 0) {
    uiSplashError(lunaText("Couldn't find neutrino.elf\n"));
    return -ENOENT;
  }

  storageProtectRuntime(NEUTRINO_ELF_PATH);
  return 0;
}

// Parses mode string into enum
ModeType parseMode(const char *modeStr) {
  if (!strncmp(modeStr, "ata", 3))
    return MODE_ATA;
  if (!strncmp(modeStr, "mx4sio", 6))
    return MODE_MX4SIO;
  if (!strncmp(modeStr, "udpfs", 5))
    return MODE_UDPFS;
  if (!strncmp(modeStr, "usb", 3))
    return MODE_USB;
  if (!strncmp(modeStr, "ilink", 5))
    return MODE_ILINK;
  if (!strncmp(modeStr, "mmce", 4))
    return MODE_MMCE;
  if (!strncmp(modeStr, "hdl", 3))
    return MODE_HDL;
  return MODE_NONE;
}

// Parses argv[0] for mode postfix
ModeType parseFilename(const char *path) {
  char *modeStr = strrchr(path, '-');
  if (!modeStr)
    return MODE_NONE;

  modeStr++;

  if (!strncmp(modeStr, "ata", 3))
    return MODE_ATA;
  if (!strncmp(modeStr, "m4s", 3))
    return MODE_MX4SIO;
  if (!strncmp(modeStr, "udpfs", 5))
    return MODE_UDPFS;
  if (!strncmp(modeStr, "usb", 3))
    return MODE_USB;
  if (!strncmp(modeStr, "ilink", 5))
    return MODE_ILINK;
  if (!strncmp(modeStr, "mmce", 4))
    return MODE_MMCE;
  if (!strncmp(modeStr, "hdl", 3))
    return MODE_HDL;

  return MODE_NONE;
}

// Parses video mode string into enum
VModeType parseVMode(const char *modeStr) {
  if (!strncmp(modeStr, "ntsc", 4))
    return VMODE_NTSC;
  if (!strncmp(modeStr, "pal", 3))
    return VMODE_PAL;
  if (!strncmp(modeStr, "480p", 4))
    return VMODE_480P;
  return VMODE_NONE;
}

// Attempts to parse argv into LAUNCHER_OPTIONS
void parseArgv(int argc, char *argv[]) {
  LAUNCHER_OPTIONS.mode = MODE_NONE;
  char *arg;
  for (int i = 0; i < argc; i++) {
    arg = argv[i];
    if ((arg == NULL) || (arg[0] != '-'))
      continue;

    // Find argument name
    char *val = strchr(arg, '=');
    if (val) {
      // Terminate argument and advance pointers to point to value and argument
      *val = '\0';
      val++;
    }
    arg++;

    if (val && !strcmp(OPTION_VMODE, arg)) {
      LAUNCHER_OPTIONS.vmode = parseVMode(val);
    } else if (val && !strcmp(OPTION_MODE, arg)) {
      LAUNCHER_OPTIONS.mode |= parseMode(val);
    } else if (val && !strcmp(OPTION_UDPFS_IP, arg)) {
      strlcpy(LAUNCHER_OPTIONS.udpfsIp, val, sizeof(LAUNCHER_OPTIONS.udpfsIp));
    } else if (val && !strcmp(OPTION_IMAGE, arg)) {
      LAUNCHER_OPTIONS.image = strdup(val);
    } else if (val && !strcmp(OPTION_RETURN_PATH, arg)) {
      strlcpy(LAUNCHER_OPTIONS.returnPath, val, sizeof(LAUNCHER_OPTIONS.returnPath));
      commandLineIgrPath = 1;
    } else if (!strcmp(OPTION_NO_INIT, arg)) {
      LAUNCHER_OPTIONS.noInit = 1;
    }
  }

  if (LAUNCHER_OPTIONS.mode == MODE_NONE)
    LAUNCHER_OPTIONS.mode = MODE_ALL;
}

// Look beside the launcher first, then in the device's LUNA directory.
int loadOptions(char *cwdPath) {
  char lineBuffer[PATH_MAX + sizeof(rootFallbackPath) + 1];
  if (!cwdPath || !*cwdPath) return -ENOENT;
  ArgumentList *options = calloc(1, sizeof(ArgumentList));
  if (!options) return -ENOMEM;

  // Open each candidate only once. A parse failure must not select an older file.
  const char *files[] = {optionsFile, rootFallbackPath};
  const char *slash = strchr(cwdPath, '/');
  int result = -ENOENT;
  for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i) {
    if (i && !slash) break;
    size_t prefix = i ? (size_t)(slash - cwdPath) : strlen(cwdPath);
    if (prefix >= sizeof(lineBuffer) - strlen(files[i])) {
      result = -ENAMETOOLONG;
      break;
    }
    memcpy(lineBuffer, cwdPath, prefix);
    strcpy(lineBuffer + prefix, files[i]);
    result = loadArgumentList(options, NULL, lineBuffer);
    if (result != -ENOENT) break;
  }
  if (result) {
    freeArgumentList(options);
    return result;
  }

  // Parse the list into Options
  Argument *arg = options->first;
  while (arg != NULL) {
    if (!arg->isDisabled) {
      if (strcmp(OPTION_VMODE, arg->arg) == 0) {
        LAUNCHER_OPTIONS.vmode = parseVMode(arg->value);
      } else if (strcmp(OPTION_MODE, arg->arg) == 0) {
        ModeType mode = parseMode(arg->value);
        LAUNCHER_OPTIONS.mode |= mode;
        configuredLibraryModes |= mode & LUNA_LIBRARY_OPT_IN_MODES;
      } else if (strcmp(OPTION_UDPFS_IP, arg->arg) == 0) {
        strlcpy(LAUNCHER_OPTIONS.udpfsIp, arg->value, sizeof(LAUNCHER_OPTIONS.udpfsIp));
      } else if (strcmp(OPTION_RETURN_PATH, arg->arg) == 0) {
        strlcpy(LAUNCHER_OPTIONS.returnPath, arg->value, sizeof(LAUNCHER_OPTIONS.returnPath));
      }
    }
    arg = arg->next;
  }
  freeArgumentList(options);

  return 0;
}

// Attempts to guess device type from path
ModeType guessDeviceType(const char *path) {
  if (!strncmp(path, "mc", 2))
    return MODE_BASIC;
  if (!strncmp(path, "mmce", 4))
    return MODE_MMCE;
  if (!strncmp(path, "ata", 3))
    return MODE_ATA;
  if (!strncmp(path, "hdd", 3))
    return MODE_HDL;
  if (!strncmp(path, "udpfs", 5))
    return MODE_UDPFS;
  if (!strncmp(path, "usb", 3))
    return MODE_USB;
  if (!strncmp(path, "mx4sio", 6))
    return MODE_MX4SIO;
  if (!strncmp(path, "ilink", 5))
    return MODE_ILINK;
  if (!strncmp(path, "mass", 4))
    return MODE_BDM;
  return MODE_NONE;
}

static void probePath(char *filePath, int probeAttempts) {
  for (int i = 0; i < probeAttempts; ++i) {
    if (i) sleep(1);
    if (!tryFile(filePath)) return;
  }
}

// Attempts to detect root device and load device drivers required for accessing CWD
// Returns root path to device ELF
char *resolveRootDevice(char *argv0) {
  char *result = strdup(argv0);
  // Load device drivers for boot path

#ifdef LUNA_EMULATOR_BUILD
  // PCSX2's direct-ELF launcher maps the ELF directory to host:, but on
  // Windows it presents argv[0] without usable path separators. Treat the
  // host device root as the current directory so adjacent config/runtime
  // files remain discoverable.
  if (!strncmp(argv0, "host:", 5)) {
    free(result);
    initModules(MODE_BASIC);
    return strdup("host:/");
  }
#endif

  ModeType device = guessDeviceType(argv0);
  if (device == MODE_BASIC) {
    initModules(MODE_BASIC);
    return result;
  } else if (device == MODE_MMCE) {
    initModules(MODE_MMCE);
    return result;
  } else if (device == MODE_HDL) {
    initModules(MODE_HDL);
    probePath(argv0, 10);
    return result;
  } else if (device == MODE_ATA) {
    initModules(MODE_ATA);
    probePath(argv0, 10);
    return result;
  } else if (device == MODE_USB) {
    initModules(MODE_USB);
    probePath(argv0, 2);
    return result;
  } else if (device == MODE_MX4SIO) {
    initModules(MODE_MX4SIO);
    probePath(argv0, 2);
    return result;
  } else if (device == MODE_BDM) {
    initModules(MODE_ATA | MODE_USB);

    if (argv0[4] == ':' || argv0[6] != '/') {
      // argv[0] is "mass:" or doesn't have a trailing slash, fix it to "mass?:/"
      int arglen = strlen(argv0) + 3;
      free(result);
      result = (char *)malloc(arglen);
      int startPos = ((argv0[5] == '/') || (argv0[5] == ':')) ? 6 : 5;
      snprintf(result, arglen, "mass?:/%s", &argv0[startPos]);
    }

    // Prefer the supplied device, then allow for BDM renumbering after reset.
    // A missing file on one volume does not rule out the remaining volumes.
    char originalIndex = argv0[4] >= '0' && argv0[4] <= '9' ? argv0[4] : '0';
    for (int pass = 0; pass < 2; pass++) {
      if (pass) {
        // Loading an unused memory-card adapter can block USB startup.
        // Keep MX4SIO boot support as a separate, clean-driver fallback.
        initStorageModules(MODE_MX4SIO, 1);
      }
      // Give the supplied volume its original retry before considering copies
      // elsewhere. Renumbered volumes share the wait between probe rounds.
      result[4] = originalIndex;
      if (!tryFile(result)) return result;
      for (int round = 0; round < 2; ++round) {
        sleep(1);
        for (int i = 0; i < 10; ++i) {
          result[4] = '0' + (originalIndex - '0' + i) % 10;
          if (!tryFile(result)) return result;
        }
      }
    }
    // Keep the original directory available to the normal config fallbacks.
    result[4] = originalIndex;
  }

  return result;
}
