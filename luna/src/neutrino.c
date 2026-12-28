// LUNA 2026
#include "common.h"
#include "devices/devices.h"
#include "devices/init.h"
#include "neutrino.h"
#include "opl_ata.h"
#include "ui/game_options.h"
#include "opl_devices.h"
#include "quick_play.h"
#include "igr_return.h"
#include "ui/ambient.h"
#include "options.h"
#include "cheat_storage.h"
#include "storage.h"
#include <debug.h>
#include <kernel.h>
#include <loadfile.h>
#include <sifrpc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Path to Neutrino ELF
char NEUTRINO_ELF_PATH[PATH_MAX + 1];
// Neutrino ELF name relative to CWD
static const char neutrinoELF[] = "neutrino.elf";
// neutrino.elf fallback paths
static char *neutrinoMCFallbackPaths[] = {
    "mcX:/APPS/neutrino/neutrino.elf",
    "mcX:/NEUTRINO/NEUTRINO.ELF",
    "mcX:/NEUTRINO/neutrino.elf",
};
static char neutrinoStorageFallbackPath[] = "/neutrino/neutrino.elf";

// Arguments
static char isoArgument[] = "dvd";
static char bsdArgument[] = "bsd";
static char bsdfsArgument[] = "bsdfs";
static char igrArgument[] = "igr";

// Neutrino bsd values
#define BSD_ATA "ata"
#define BSD_MX4SIO "mx4sio"
#define BSD_UDPFS "udpfs"
#define BSD_USB "usb"
#define BSD_ILINK "ilink"
#define BSD_MMCE "mmce"

// Neutrino bsdfs values
#define BSDFS_HDL "hdl"

int launchELF(int argc, char *argv[]);
#define LAUNCH_ARGS_BYTES (12 * 1024)

static int useOpl(Target *target, ArgumentList *arguments) {
  Argument *core = getArgument(arguments, "luna_core");
  return core && !core->isDisabled && core->value && !strcmp(core->value, "opl") &&
         lunaOplDevice(target->device->mode) != NULL;
}

const char *sharedLaunchProblem(Target *target, ArgumentList *arguments) {
  const char *problem = storageConfigProblem();
  if (problem) return problem;
  if (STORAGE_SETTINGS.mmceMode != MMCE_SHARED) return NULL;
  if (!STORAGE_SETTINGS.mmceCard || !STORAGE_SETTINGS.mmceChannel)
    return "Check Shared Card Number and Channel in Storage.";
  if ((LAUNCHER_OPTIONS.mode | target->device->mode) & MODE_MX4SIO)
    return "Disable MX4SIO before using MMCE Shared.";
  for (Argument *a = arguments->first; a; a = a->next) {
    if (a->isDisabled) continue;
    if (isPS2FileCard(a))
      return "MMCE Shared requires physical PS2 cards. Disable file VMCs.";
  }
  if (useOpl(target, arguments)) {
    if (lunaGetOplCompatMask(arguments) & OPL_COMPAT_DISABLE_IGR)
      return "Enable OPL in-game reset to use MMCE Shared.";
  } else {
    Argument *off = getArgument(arguments, "luna_neutrino_disable_igr");
    if ((off && !off->isDisabled) || !*lunaIgrReturnPath())
      return "Enable Neutrino IGR and a return path for MMCE Shared.";
  }
  return NULL;
}

int launchTitleArgumentsFit(Target *target, ArgumentList *arguments, const char *payload) {
  // Reserve space for bsd, bsdfs, dvd, pfs, qb, igr and udpfs_ip added at launch.
  size_t returnBytes = strlen(LAUNCHER_OPTIONS.returnPath);
  size_t customReturnBytes = strlen(lunaIgrCustomPath());
  if (returnBytes < customReturnBytes) returnBytes = customReturnBytes;
  size_t bytes = 1024 + strlen(target->fullPath) + returnBytes;
  for (Argument *arg = arguments->first; arg; arg = arg->next)
    bytes += sizeof(char *) + strlen(arg->arg) + (arg->value ? strlen(arg->value) : 0) + 3;
  bytes += strlen(NEUTRINO_ELF_PATH) + (payload ? strlen(payload) + 16 : 0);
  return bytes <= LAUNCH_ARGS_BYTES;
}

// Assembles argument lists into argv for loader.elf.
// Expects argv to be initialized with at least (arguments->total) elements.
int assembleArgv(ArgumentList *arguments, char **argv[]) {
  Argument *curArg = arguments->first;
  int argCount = 1; // argv[0] is always neutrino.elf
  int argSize = 0;

  (*argv)[0] = NEUTRINO_ELF_PATH;
  if (STORAGE_SETTINGS.mmceMode == MMCE_SHARED) {
    // Keep the required option before any custom end-of-options marker.
    char *shared = malloc(32);
    if (!shared) mmceLaunchError("Could not prepare MMCE arguments.");
    snprintf(shared, 32, "-mmce-shared=%u,%u", (unsigned)STORAGE_SETTINGS.mmceCard,
             (unsigned)STORAGE_SETTINGS.mmceChannel);
    (*argv)[argCount++] = shared;
  }
  while (curArg != NULL) {
    if (!curArg->isDisabled && strncmp(curArg->arg, "dbc", 3) != 0 &&
        strcmp(curArg->arg, "mmce-shared") != 0 &&
        !(STORAGE_SETTINGS.mmceMode == MMCE_SHARED &&
          (!strcmp(curArg->arg, "mmce-gameid") ||
           !strcmp(curArg->arg, "mc0") || !strcmp(curArg->arg, "mc1"))) &&
        strcmp(curArg->arg, "luna_core") != 0 &&
        strcmp(curArg->arg, "luna_ps1_code_validation") != 0 &&
        strcmp(curArg->arg, "luna_ps1_hdtv_fix") != 0 &&
        strcmp(curArg->arg, "luna_ps1_start_disc") != 0 &&
        strcmp(curArg->arg, "luna_opl_compat") != 0 &&
        strcmp(curArg->arg, "luna_opl_gsm") != 0 &&
        strcmp(curArg->arg, "luna_opl_field_flip") != 0 &&
        strcmp(curArg->arg, "luna_neutrino_disable_igr") != 0) {
      argSize = strlen(curArg->arg) + (curArg->value ? strlen(curArg->value) : 0) + 3; // + \0, = and -
      char *value = malloc(argSize);
      if (!value) return -1;

      if (!curArg->value || !strlen(curArg->value))
        snprintf(value, argSize, "-%s", curArg->arg);
      else
        snprintf(value, argSize, "-%s=%s", curArg->arg, curArg->value);

      (*argv)[argCount] = value;
      argCount++;
    }
    curArg = curArg->next;
  }

  return argCount;
}

// Launches target, passing arguments to Neutrino.
// Expects arguments to be initialized
void launchTitle(Target *target, ArgumentList *arguments) {
  char *payload = NULL;
  char error[160];
  if (lunaCheatsPrepareForLaunch(target, NULL, arguments && arguments->cheatSettingsAbsent,
                                 &payload, error, sizeof(error))) {
    return;
  }
  launchTitleWithCheatProgress(target, arguments, payload, NULL, NULL);
  free(payload);
}

void launchTitleWithCheatProgress(Target *target, ArgumentList *arguments,
                                  const char *payload,
                                  LaunchProgressCallback progress, void *userdata) {
  if (!launchTitleArgumentsFit(target, arguments, payload)) {
    return;
  }
  // LUNA metadata is not a Neutrino command-line option. A missing or disabled
  // setting keeps the existing Neutrino default.
  const char *problem = sharedLaunchProblem(target, arguments);
  if (problem) mmceLaunchError(problem);
  if (useOpl(target, arguments)) {
    launchOplTitle(target, arguments, payload, progress, userdata);
    if (STORAGE_SETTINGS.mmceMode == MMCE_SHARED)
      mmceLaunchError("OPL could not prepare this game. Card unchanged.");
  }
  // Append arguments
  char *bsdValue;
  // Map target device index to Neutrino bsd argument
  switch (target->device->mode) {
  case MODE_ATA:
    bsdValue = BSD_ATA;
    break;
  case MODE_MX4SIO:
    bsdValue = BSD_MX4SIO;
    break;
  case MODE_UDPFS:
    bsdValue = BSD_UDPFS;
    break;
  case MODE_USB:
    bsdValue = BSD_USB;
    break;
  case MODE_ILINK:
    bsdValue = BSD_ILINK;
    break;
  case MODE_MMCE:
    bsdValue = BSD_MMCE;
    break;
  case MODE_HDL:
    bsdValue = BSD_ATA;
    if (!insertArgument(arguments, bsdfsArgument, BSDFS_HDL)) return;
    {
      Argument *mc0 = getArgument(arguments, "mc0");
      Argument *mc1 = getArgument(arguments, "mc1");
      int pfsCard = (mc0 && !mc0->isDisabled && mc0->value &&
                     !strncmp(mc0->value, "pfs0:", 5)) ||
                    (mc1 && !mc1->isDisabled && mc1->value &&
                     !strncmp(mc1->value, "pfs0:", 5));
      if (pfsCard) {
        const char *partition = getMountedPFSPartition();
        if (partition == NULL) {
          return;
        }
        if (!insertArgument(arguments, "pfs", partition)) return;
      }
    }
    break;
  default:
    return;
  }

  if (progress != NULL)
    progress(LAUNCH_STAGE_SYNCING, userdata);

  if (updateLastLaunchedTitle(target->device, target->fullPath)) {
  }

  // Sync storage device before loading Neutrino
  if (target->device->sync)
    target->device->sync();

  // Append bsd and ISO path
  if (!insertArgument(arguments, bsdArgument, bsdValue) ||
      !insertArgument(arguments, isoArgument, target->fullPath)) return;
  if (STORAGE_SETTINGS.mmceMode == MMCE_PER_GAME &&
      !insertArgument(arguments, "mmce-gameid", "")) return;
  if (target->device->mode == MODE_UDPFS && LAUNCHER_OPTIONS.udpfsIp[0] &&
      !insertArgument(arguments, "udpfs_ip", LAUNCHER_OPTIONS.udpfsIp)) return;
  Argument *disableIgr = getArgument(arguments, "luna_neutrino_disable_igr");
  const char *returnPath = lunaIgrReturnPath();
  if (returnPath[0] && (!disableIgr || disableIgr->isDisabled) &&
      !insertArgument(arguments, igrArgument, returnPath)) return;
  // Use quickboot except on HDL, which requires hdlfs.
  if (target->device->mode != MODE_HDL && !insertArgument(arguments, "qb", "")) return;

  // Assemble argv
  char **argv = malloc(((arguments->total) + 2) * sizeof(char *));
  int argCount = argv ? assembleArgv(arguments, &argv) : -1;
  if (argCount < 0) {
    if (STORAGE_SETTINGS.mmceMode == MMCE_SHARED)
      mmceLaunchError("Cannot prepare game arguments. Card unchanged.");
    return;
  }
  if (payload != NULL) {
    char **expanded = realloc(argv, (argCount + 1) * sizeof(char *));
    if (!expanded) return;
    argv = expanded;
    argv[argCount] = malloc(strlen(payload) + 9);
    if (!argv[argCount]) return;
    sprintf(argv[argCount++], "-cheats=%s", payload);
  }
  size_t handoffSize = argCount * sizeof(char *);
  for (int i = 0; i < argCount; i++) handoffSize += strlen(argv[i]) + 1;
  if (handoffSize > LAUNCH_ARGS_BYTES) {
    return;
  }

  if (progress != NULL)
    progress(LAUNCH_STAGE_STARTING, userdata);

  if (quickPlayExport(target) && STORAGE_SETTINGS.mmceMode == MMCE_SHARED)
    mmceLaunchError("Could not write RePlay to the Boot Card.");
  // The launcher is about to replace its own memory with Neutrino.
  ambientStop();
  launchELF(argCount, argv);
}

// Attempts to find neutrino.elf at current path or one of fallback paths
int findNeutrinoELF(char *cwdPath) {
  if (cwdPath && cwdPath[0] != '\0') {
    // If path is valid, try it
    strcpy(NEUTRINO_ELF_PATH, cwdPath);
    strcat(NEUTRINO_ELF_PATH, neutrinoELF);
    if (!tryFile(NEUTRINO_ELF_PATH))
      return 0;
  }

#ifdef LUNA_EMULATOR_BUILD
  // Direct-ELF gameargs replace argv[0], so the forwarder has no CWD path.
  // Keep its runtime payload discovery beside the emulator's launched ELF.
  if (!tryFile("host:/neutrino.elf")) {
    strcpy(NEUTRINO_ELF_PATH, "host:/neutrino.elf");
    return 0;
  }
#endif

  // If neutrino.elf doesn't exist in CWD and all modules are loaded, try fallback paths on storage devices
  struct DeviceMapEntry *device;
  for (int i = 0; i < MAX_DEVICES; i++) {
    NEUTRINO_ELF_PATH[0] = '\0';
    if (deviceModeMap[i].mode == MODE_NONE)
      break;

    if (deviceModeMap[i].metadev)
      device = deviceModeMap[i].metadev;
    else
      device = &deviceModeMap[i];

    if (device->mountpoint != NULL) {
      strcpy(NEUTRINO_ELF_PATH, device->mountpoint);
      strcat(NEUTRINO_ELF_PATH, neutrinoStorageFallbackPath);
      if (!tryFile(NEUTRINO_ELF_PATH))
        return 0;
    }
  }

  // Try MMCE if init type is EXTENDED or FULL
  for (int i = 0; i < 2; i++) {
    sprintf(NEUTRINO_ELF_PATH, "mmce%d:%s", i, neutrinoStorageFallbackPath);
    if (!tryFile(NEUTRINO_ELF_PATH))
      return 0;
  }

  // Fallback to memory card paths
  NEUTRINO_ELF_PATH[0] = '\0';
  for (int i = 0; i < 2; i++) {
    for (int j = 0; j < (sizeof(neutrinoMCFallbackPaths) / sizeof(char *)); j++) {
      neutrinoMCFallbackPaths[j][2] = i + '0';
      if (!tryFile(neutrinoMCFallbackPaths[j])) {
        strcpy(NEUTRINO_ELF_PATH, neutrinoMCFallbackPaths[j]);
        return 0;
      }
    }
  }

  if (NEUTRINO_ELF_PATH[0] == '\0') {
    return -ENOENT;
  }
  return 0;
}

__attribute__((section("._launch_args"))) // Place launchArgs in the _launch_args memory section
__attribute__((aligned(16)))              // Align the pointer
static char launchArgs[LAUNCH_ARGS_BYTES] __attribute__((aligned(16)));
__attribute__((section("._launch_args")))
static char launchReference[64];
__attribute__((section("._launch_args")))
static char *launchReferenceArgv[2];

void *lunaElfLaunchWorkspace(size_t bytes) {
  return bytes <= sizeof(launchArgs) ? launchArgs : NULL;
}

__attribute__((section("._launch_elf"))) // Place launchELF in the _launch_elf memory section
__attribute__((noreturn))                // Mark as noreturn
int launchELF(int argc, char *argv[]) {
  // Set the stack pointer location to point to the end of the unused kernel region to use as a stack
  asm volatile("move $sp, %0\n" : : "r"(0xffff0) : "memory");

  t_ExecData elfdata = {0};

  // Wipe Neutrino ELF memory regions
  const int memorySize = GetMemorySize();
  for (int i = 0x1000000; i < memorySize; i += 64) {
    asm volatile("\tsq $0, 0(%0) \n"
                 "\tsq $0, 16(%0) \n"
                 "\tsq $0, 32(%0) \n"
                 "\tsq $0, 48(%0) \n" ::"r"(i));
  }

  // Writeback data cache before loading ELF.
  FlushCache(WRITEBACK_DCACHE);

  // Load Neutrino ELF into memory
  SifLoadFileInit();
  int ret = SifLoadElf(argv[0], &elfdata);
  SifLoadFileExit();
  if (!(ret == 0 && elfdata.epc != 0)) {
    init_scr();
    scr_clear();
    scr_printf(".\n\n\n\tFailed to load neutrino.elf: %d\n", ret);
    __builtin_trap();
  }

  // Copy launch arguments from user memory into kernel memory
  char **largv = (char **)launchArgs;
  char *argStart = launchArgs + (argc * sizeof(char *));
  for (int i = 0; i < argc; i++) {
    strcpy(argStart, argv[i]);
    largv[i] = argStart;
    argStart += strlen(largv[i]) + 1;
  }
  // The kernel and ps2-packer startup reserve only 16 argv slots / 256 bytes.
  // Keep longer lists resident and let the paired Neutrino copy them in main.
  int execArgc = argc;
  char **execArgv = largv;
  size_t bytes = (size_t)(argStart - launchArgs);
  if (argc > 16 || bytes - argc * sizeof(char *) > 256) {
    strcpy(launchReference, "neutrino.elf");
    snprintf(launchReference + 13, sizeof(launchReference) - 13,
             "-luna-args=%08x:%08x:%08x",
             (unsigned int)(uintptr_t)launchArgs, (unsigned int)bytes, (unsigned int)argc);
    launchReferenceArgv[0] = launchReference;
    launchReferenceArgv[1] = launchReference + 13;
    execArgc = 2;
    execArgv = launchReferenceArgv;
  }

  // The rest of the code doesn't use libc functions
  // Clear the launcher's memory before handing control to Neutrino.
  for (int i = 0x100000; i < 0x1000000; i += 64) {
    asm volatile("\tsq $0, 0(%0) \n"
                 "\tsq $0, 16(%0) \n"
                 "\tsq $0, 32(%0) \n"
                 "\tsq $0, 48(%0) \n" ::"r"(i));
  }

  FlushCache(WRITEBACK_DCACHE);
  FlushCache(INVALIDATE_ICACHE);
  TerminateLibrary();
  _ExecPS2((void *)elfdata.epc, (void *)elfdata.gp, execArgc, execArgv);
  KExit(-1);
  __builtin_trap();
}
