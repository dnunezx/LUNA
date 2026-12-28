#include "devices/init.h"
#include "common.h"
#include "ui/ui.h"
#include "ui/ambient.h"
#include "storage.h"
#include <ctype.h>
#include <errno.h>
#include <debug.h>
#include <fcntl.h>
#include <hdd-ioctl.h>
#include <iopcontrol.h>
#include <kernel.h>
#include <libpwroff.h>
#include <loadfile.h>
#include <sbv_patches.h>
#include <sifrpc.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>

// Macros for loading embedded IOP modules
#define IRX_DEFINE(mod)                                                                                                                              \
  extern unsigned char mod##_irx[] __attribute__((aligned(16)));                                                                                     \
  extern uint32_t size_##mod##_irx

// Defines moduleList entry for embedded module
#define INT_MODULE(mod, mode) {#mod, mod##_irx, &size_##mod##_irx, mode}

// Embedded IOP modules
IRX_DEFINE(iomanX);
IRX_DEFINE(fileXio);
IRX_DEFINE(poweroff);
IRX_DEFINE(sio2man);
IRX_DEFINE(mcman);
IRX_DEFINE(mcserv);
IRX_DEFINE(freepad);
IRX_DEFINE(mmceman);
IRX_DEFINE(ps2dev9);
IRX_DEFINE(bdm);
IRX_DEFINE(bdmfs_fatfs);
IRX_DEFINE(ata_bd);
IRX_DEFINE(usbd_mini);
IRX_DEFINE(usbmass_bd_mini);
IRX_DEFINE(mx4sio_bd_mini);
IRX_DEFINE(iLinkman);
IRX_DEFINE(IEEE1394_bd_mini);
IRX_DEFINE(smap);
IRX_DEFINE(ministack);
IRX_DEFINE(udpfs_ioman);
IRX_DEFINE(ps2hdd_bdm);
IRX_DEFINE(ps2fs);

typedef struct ModuleListEntry {
  const char *name;
  unsigned char *irx;
  const uint32_t *size;
  ModeType mode;
} ModuleListEntry;

static const ModuleListEntry moduleList[] = {
    //
    // Base modules
    //
    INT_MODULE(iomanX, MODE_ALL),
    INT_MODULE(fileXio, MODE_ALL),
    INT_MODULE(poweroff, MODE_ALL),
    INT_MODULE(sio2man, MODE_ALL),
    INT_MODULE(mcman, MODE_ALL),
    INT_MODULE(mcserv, MODE_ALL),
    INT_MODULE(freepad, MODE_ALL),
    INT_MODULE(mmceman, MODE_ALL), // MMCE driver
    //
    // Backend modules
    //
    // DEV9
    INT_MODULE(ps2dev9, MODE_UDPFS | MODE_ATA | MODE_HDL),
    // BDM
    INT_MODULE(bdm, MODE_BDM),
    // FAT/exFAT
    INT_MODULE(bdmfs_fatfs, MODE_BDM),
    // UDPFS
    INT_MODULE(smap, MODE_UDPFS),
    INT_MODULE(ministack, MODE_UDPFS),
    INT_MODULE(udpfs_ioman, MODE_UDPFS),
    // ATA
    INT_MODULE(ata_bd, MODE_ATA | MODE_HDL),
    // USBD
    INT_MODULE(usbd_mini, MODE_USB),
    // USB Mass Storage
    INT_MODULE(usbmass_bd_mini, MODE_USB),
    // MX4SIO
    INT_MODULE(mx4sio_bd_mini, MODE_MX4SIO),
    // iLink
    INT_MODULE(iLinkman, MODE_ILINK),
    // iLink Mass Storage
    INT_MODULE(IEEE1394_bd_mini, MODE_ILINK),
    // PS2HDD driver
    INT_MODULE(ps2hdd_bdm, MODE_HDL),
    // PFS driver
    INT_MODULE(ps2fs, MODE_HDL),
};
#define MODULE_COUNT sizeof(moduleList) / sizeof(ModuleListEntry)

static int loadModule(const ModuleListEntry *mod);

uint32_t loadedModules = 0;
uint8_t isWarmReboot = 0;
static int storageBestEffort;
static ModeType storageFailures;

ModeType initStorageModules(ModeType modes, int restart) {
  if (restart) {
    loadedModules = 0;
    LAUNCHER_OPTIONS.mode = MODE_NONE;
  }
  storageBestEffort = 1;
  storageFailures = MODE_NONE;
  if (initModules(modes) != 0) storageFailures |= modes;
  storageBestEffort = 0;
  return storageFailures;
}

void powerOffConsole(void) {
  // Finish metadata writes before shutting down the HDD and DEV9.
  if (LAUNCHER_OPTIONS.mode & MODE_HDL) {
    fileXioDevctl("pfs:", PDIOC_CLOSEALL, NULL, 0, NULL, 0);
    fileXioSync("pfs0:", FXIO_WAIT);
    fileXioUmount("pfs0:");
  }
  if (LAUNCHER_OPTIONS.mode & (MODE_ATA | MODE_HDL | MODE_UDPFS))
    fileXioDevctl("dev9x:", DDIOC_OFF, NULL, 0, NULL, 0);

  poweroffShutdown();
}

static void powerButtonPressed(void *arg) {
  (void)arg;
  powerOffConsole();
}

int exitToBrowser(void) {
  // UI workers, input and storage are already closed/synced. Let the ROM
  // loader handle the IOP handoff, as wLaunchELF does for its Browser action.
  // Keep SIF services available until ExecOSD takes control.
  char *args[] = {"BootBrowser"};
  ExecOSD(1, args);
  return -EIO;
}

// Initializes IOP modules
int initModules(ModeType modeType) {
  switch (modeType) {
  case MODE_NONE:
    // For MODE_NONE, only init RPC and fileXio
    sceSifInitRpc(0);
    fileXioInit();
    return 0;
  case MODE_ALL:
    // If MODE_ALL is received, clear state and force IOP reboot
    loadedModules = 0;
    LAUNCHER_OPTIONS.mode = 0;
    break;
  case MODE_MX4SIO:
    // Force IOP reboot if MMCE is initialized
    if (LAUNCHER_OPTIONS.mode & MODE_MMCE) {
      loadedModules = 0;
      LAUNCHER_OPTIONS.mode = 0;
    }
    break;
  case MODE_MMCE:
    // Force IOP reboot if MX4SIO is initialized
    if (LAUNCHER_OPTIONS.mode & MODE_MX4SIO) {
      loadedModules = 0;
      LAUNCHER_OPTIONS.mode = 0;
    }
    break;
  default:
    break;
  }
  int ret = 0;

  // Skip rebooting IOP if modules were loaded previously
  if (!loadedModules) {
    ambientForgetDrivers();
    if (isWarmReboot)
      fileXioExit();

    while (!SifIopReset("", 0)) {
    };
    while (!SifIopSync()) {
    };

    // Initialize the RPC manager
    sceSifInitRpc(0);

    // Apply patches required to load modules from EE RAM
    sbv_patch_enable_lmb();
    sbv_patch_disable_prefix_check();
    if (!isWarmReboot)
      // Patching fileio twice makes IOP crash when Neutrino tries to access files
      sbv_patch_fileio();

    isWarmReboot = 1;
  }

  // Load modules
  for (int i = 0; i < MODULE_COUNT; i++) {
    if ((moduleList[i].mode != MODE_ALL) && !(modeType & moduleList[i].mode)) {
      continue;
    }

    if ((modeType & MODE_MX4SIO) && !strcmp(moduleList[i].name, "mmceman"))
      continue; // Do not load mmceman if MX4SIO mode is enabled to avoid conflicts

    if (loadedModules & (1 << i)) // Ignore already loaded modules
      continue;

    if ((moduleList[i].irx != NULL) && (moduleList[i].size != NULL)) {
      if ((ret = loadModule(&moduleList[i]))) {
        if ((modeType == MODE_ALL || storageBestEffort) && (moduleList[i].mode != MODE_ALL)) {
          // Ignore errors and disable the failed mode when loading all modes
          storageFailures |= modeType & moduleList[i].mode;
          modeType &= ~(moduleList[i].mode);
          LAUNCHER_OPTIONS.mode &= ~(moduleList[i].mode);
          continue;
        }

        uiSplashError("Failed to initialize module %s: %d\n", moduleList[i].name, ret);
        return ret;
      }
      loadedModules |= (1 << i);

      // Introduce delay to prevent ps2hdd module from hanging
      if ((modeType & MODE_HDL) && !strcmp(moduleList[i].name, "ata_bd"))
        sleep(1);

      // Explicitly init fileXio
      if (!strcmp(moduleList[i].name, "fileXio"))
        fileXioInit();
    }
  }

  LAUNCHER_OPTIONS.mode |= modeType;
  poweroffSetCallback(powerButtonPressed, NULL);
  return 0;
}

static int loadModule(const ModuleListEntry *mod) {
  // Descriptor (-o) and buffer (-n) limits. Each IRX argument ends in NUL.
  static const char hddArgs[] = "-o\0" "4\0"  "-n\0" "20";
  static const char pfsArgs[] = "-o\0" "10\0" "-n\0" "40";
  char ipArg[sizeof("ip=") - 1 + sizeof(LAUNCHER_OPTIONS.udpfsIp)] = {0};
  const char *args = NULL;
  int argLength = 0;

  if (mod->irx == ps2hdd_bdm_irx) {
    args = hddArgs;
    argLength = sizeof(hddArgs);
  } else if (mod->irx == ps2fs_irx) {
    args = pfsArgs;
    argLength = sizeof(pfsArgs);
  } else if (mod->irx == ministack_irx) {
    if (!LAUNCHER_OPTIONS.udpfsIp[0] && parseIPConfig() <= 0)
      return -EINVAL;
    snprintf(ipArg, sizeof(ipArg), "ip=%s", LAUNCHER_OPTIONS.udpfsIp);
    args = ipArg;
    argLength = sizeof(ipArg);
  }

  int iopret = 0;
  int ret = SifExecModuleBuffer(mod->irx, *mod->size, argLength, args, &iopret);
  if (ret >= 0)
    ret = 0;
  if (iopret == 1)
    ret = iopret;
  return ret;
}

// Tries to read SYS-CONF/IPCONFIG.DAT from memory card
int parseIPConfig() {
  // The 'X' in "mcX" will be replaced with memory card number
  static char ipconfigPath[] = "mcX:/SYS-CONF/IPCONFIG.DAT";

  int ipconfigFd = -1, count = 0;
  char ipAddr[16] = {0};
  for (char i = '0'; i < '2'; i++) {
    ipconfigPath[2] = i;
    // Attempt to open IPCONFIG.DAT
    ipconfigFd = open(ipconfigPath, O_RDONLY);
    if (ipconfigFd >= 0) {
      count = read(ipconfigFd, ipAddr, sizeof(ipAddr) - 1);
      close(ipconfigFd);
      break;
    }
  }

  if (ipconfigFd < 0 || count <= 0)
    return -ENOENT;

  ipAddr[count] = '\0';
  count = 0;
  // In case IP address is shorter than 15 chars
  while (ipAddr[count] && !isspace((unsigned char)ipAddr[count])) {
    // Advance index until we read a whitespace character
    count++;
  }

  ipAddr[count] = '\0';
  if (!ipAddr[0] || !storageValidIP(ipAddr)) return -EINVAL;
  strlcpy(LAUNCHER_OPTIONS.udpfsIp, ipAddr, sizeof(LAUNCHER_OPTIONS.udpfsIp));
  return strlen(LAUNCHER_OPTIONS.udpfsIp);
}
