#include "devices/devices.h"
#include "common.h"
#include "ui/ui.h"
#include <errno.h>
#include <kernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <usbhdfsd-common.h>

// Used to get BDM driver name and make devctl calls
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <io_common.h>

// Function used to initialize device map entry.
// Must initialize DeviceMapEntries in deviceModeMap and return number of found devices or negative error number.
// newDeviceIdx is the first free index in deviceModeMap array
typedef int (*backendInitFunc)(int newDeviceIdx);

typedef struct {
  char *name;
  ModeType targetModes;
  backendInitFunc initFunction;
} SupportedBackends;

int initBDMDevices();
int initMMCEDevices();
int initUDPFSDevices();
int initHDL();

// List of modules to load
static SupportedBackends backends[] = {
    {.name = "MMCE", .initFunction = (void *)initMMCEDevices, .targetModes = MODE_MMCE},
    {.name = "UDPFS", .initFunction = (void *)initUDPFSDevices, .targetModes = MODE_UDPFS},
    {.name = "BDM", .initFunction = (void *)initBDMDevices, .targetModes = MODE_ATA | MODE_MX4SIO | MODE_USB | MODE_ILINK},
    {.name = "HDL", .initFunction = (void *)initHDL, .targetModes = MODE_HDL},
};

// Contains all available devices.
// Device must be ignored if mode is MODE_ALL or MODE_NONE
struct DeviceMapEntry deviceModeMap[MAX_DEVICES] = {};
static ModeType discoveryFailures;

ModeType deviceDiscoveryFailures(void) { return discoveryFailures; }

int buildCoverArtPath(char *path, size_t size, const struct DeviceMapEntry *device,
                      const char *titleId) {
  if (!device || !titleId) return -EINVAL;
  if (device->metadev) device = device->metadev;
  if (!device->mountpoint) return -EINVAL;
  int length = snprintf(path, size, "%s/ART/%s_COV.png", device->mountpoint, titleId);
  return length >= 0 && (size_t)length < size ? 0 : -ENAMETOOLONG;
}

void syncDeviceMap(void) {
  int pfs = 0;
  for (int i = 0; i < MAX_DEVICES; i++) {
    if (deviceModeMap[i].sync) deviceModeMap[i].sync();
    if (deviceModeMap[i].metadev) pfs = 1;
  }
  if (pfs) fileXioUmount("pfs0:");
}

void freeDeviceMapEntries(struct DeviceMapEntry *entries) {
  for (int i = 0; i < MAX_DEVICES; i++) {
    free(entries[i].mountpoint);
    if (entries[i].metadev) {
      free(entries[i].metadev->mountpoint);
      free(entries[i].metadev);
    }
    memset(&entries[i], 0, sizeof(entries[i]));
  }
}

// Initializes device mode map and returns device count
int initDeviceMap() {
  int deviceCount = 0;
  int res = 0;
  discoveryFailures = MODE_NONE;
  for (int i = 0; i < sizeof(backends) / sizeof(SupportedBackends); i++) {
    if (!(backends[i].targetModes & LAUNCHER_OPTIONS.mode)) {
      // Skip initializing unneeded backends
      continue;
    }
    if (deviceCount >= MAX_DEVICES) {
      discoveryFailures |= backends[i].targetModes & LAUNCHER_OPTIONS.mode;
      continue;
    }

    if ((res = backends[i].initFunction(deviceCount)) < 0) {
      if (res != -ENODEV)
        discoveryFailures |= backends[i].targetModes & LAUNCHER_OPTIONS.mode;
      // A backend can fail after registering several devices. Release all
      // unpublished entries, not just its first slot.
      for (int slot = deviceCount; slot < MAX_DEVICES; slot++) {
        free(deviceModeMap[slot].mountpoint);
        if (deviceModeMap[slot].metadev) {
          free(deviceModeMap[slot].metadev->mountpoint);
          free(deviceModeMap[slot].metadev);
        }
        memset(&deviceModeMap[slot], 0, sizeof(deviceModeMap[slot]));
      }
      continue;
    }
    deviceCount += res;
  }
  return deviceCount;
}
