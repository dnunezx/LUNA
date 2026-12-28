#ifndef _DEVICES_H_
#define _DEVICES_H_

#include "common.h"
#include "target.h"
#include <stddef.h>

#define MAX_DEVICES 20

// A partial scan owns validated targets but could not inspect every item.
#define TITLE_SCAN_PARTIAL 1

// Both refreshes re-identify VCDs. Only a manual rescan also reopens PS2 ISOs.
typedef enum { RESCAN_NONE, RESCAN_ALL_IDS, RESCAN_VCD_IDS } RescanPolicy;

// Returns 0 for a complete scan, TITLE_SCAN_PARTIAL for recoverable omissions,
// or a negative error when results cannot be used (-ENOENT means empty).
typedef int (*titleScanFunc)(TargetList *result, struct DeviceMapEntry *device);
// Must sync the device
typedef void (*syncFunc)();

// Device map entry
struct DeviceMapEntry {
  char *mountpoint;               // Device mountpoint
  syncFunc sync;                  // Must sync the device
  titleScanFunc scan;             // Function used for scanning the device entry for titles. Can be NULL if device must be ignored during scanning. Might not be present in deviceModeMap
  struct DeviceMapEntry *metadev; // If set, cover art and options will be loaded from metadata device instead of this device. Set during initialization
  ModeType mode;                  // Device driver
  uint8_t index;                  // BDM internal device driver number, must be used for passing paths to Neutrino
  uint8_t rescan;                 // RESCAN_* policy for the current scan.
  uint8_t replay;                 // PS2-only ROCKET lookup, never used for a displayed library.
};

// Contains all available devices.
// Device must be ignored if mode is MODE_ALL or MODE_NONE
extern struct DeviceMapEntry deviceModeMap[];

// Covers live on the title's metadata volume when the device supplies one.
int buildCoverArtPath(char *path, size_t size, const struct DeviceMapEntry *device,
                      const char *titleId);

// Reads a BDM mount's driver mode and device number.
int getBDMDeviceDriver(char *mountpoint, struct DeviceMapEntry *entry);

// Initializes device mode map and returns device count
int initDeviceMap();
// Backends that failed with I/O/allocation errors during the latest discovery.
ModeType deviceDiscoveryFailures(void);
void freeDeviceMapEntries(struct DeviceMapEntry *entries);
void syncDeviceMap(void);

// Switch enabled physical MMCE cards and return the slots requiring IGR restore.
void mmceMountShared(void);
void mmceLaunchError(const char *reason) __attribute__((noreturn));
unsigned int mmceMountVMC(char *titleID, int switchLauncherCard);

// Name of the APA/PFS metadata partition currently mounted at pfs0:.
const char *getMountedPFSPartition(void);

//
// Device-specific scanning functions
//

// Scans given storage device for ISO files and appends valid launch candidates to TargetList
// Uses the complete/partial/error contract of titleScanFunc above.
// Implemented in devices_iso.c
int findISO(TargetList *list, struct DeviceMapEntry *device);

// Scans given APA HDD for HDL partitions and appends valid launch candidates to TargetList
// Returns 0 if successful, non-zero if no targets were found or an error occurs
// Implemented in devices_hdl.c
int findHDLTargets(TargetList *result, struct DeviceMapEntry *device);

#endif
