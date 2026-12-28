// Implements support for APA-formatted HDD with HDL partitions
#include "common.h"
#include "devices/devices.h"
#include "ui/ui.h"
#include <hdd-ioctl.h>
#include <stdio.h>
#include <stdlib.h>

// Used to access APA partitions and read raw sectors
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <io_common.h>

#define OPL_CONF_PARTITION_ARG "hdd_partition"
#define PFS_MOUNTPOINT "pfs0:"
static char mountedPFSPartition[PATH_MAX + 1];

const char *getMountedPFSPartition(void) {
  return mountedPFSPartition[0] ? mountedPFSPartition : NULL;
}

// Checks and returns 0 if hdd0 contains APA partition table
int checkAPAHeader() {
  int result = -1;

  // Allocate memory for storing data for the first sector.
  uint8_t *pSectorData = (uint8_t *)malloc(512);
  if (pSectorData == NULL) {
    return -ENOMEM;
  }

  // Read the sector via devctl
  hddAtaTransfer_t *args = (hddAtaTransfer_t *)pSectorData;
  args->lba = 0;
  args->size = 1;
  result = fileXioDevctl("hdd0:", HDIOC_READSECTOR, args, sizeof(hddAtaTransfer_t), pSectorData, 512);
  if (result < 0) {
    free(pSectorData);
    return -EIO;
  }

  // Test if sector contains APA magic
  if (strncmp((const char *)&pSectorData[4], "APA", 3)) {
    result = 1; // Sector doesn't contain APA magic
  }

  free(pSectorData);
  return result;
}

// Parses OPL configuraton file for OPL partition from
// __common/OPL/conf_hdd.cfg and returns partition path for mounting.
// Returns NULL if config is invalid or conf_hdd.cfg doesn't exist.
char *readOPLConfig() {
  if (fileXioMount(PFS_MOUNTPOINT, "hdd0:__common", FIO_MT_RDONLY))
    return NULL;

  char buf[PATH_MAX];
  buf[0] = '\0';

  FILE *fd = fopen("pfs0:OPL/conf_hdd.cfg", "rb");
  if (!fd) {
    fileXioUmount(PFS_MOUNTPOINT);
    return NULL;
  }

  while (fgets(buf, sizeof(buf), fd) != NULL) {
    if (!strncmp(buf, OPL_CONF_PARTITION_ARG, sizeof(OPL_CONF_PARTITION_ARG) - 1))
      break;

    buf[0] = '\0';
  }
  fclose(fd);
  fileXioUmount(PFS_MOUNTPOINT);

  if (buf[0] == '\0')
    return NULL;

  char *val = strchr(buf, '=');
  if (!val)
    return NULL;

  val++; // Point to argument value

  // Remove newline from value
  char *newline = NULL;
  if ((newline = strchr(val, '\r')) != NULL)
    *newline = '\0';
  else if ((newline = strchr(val, '\n')) != NULL)
    *newline = '\0';

  // Set partition name
  char *partitionName = calloc(sizeof(char), strlen(val) + 6);
  if (!partitionName) return NULL;
  strcpy(partitionName, "hdd0:");
  strcat(partitionName, val);

  // Close the file after reading
  return partitionName;
}

// Creates DeviceMapEntry for metadata device
struct DeviceMapEntry *createMetadataEntry(char *partitionPath) {
  struct DeviceMapEntry *dev = calloc(1, sizeof(struct DeviceMapEntry));
  if (!dev) return NULL;
  dev->scan = NULL;
  dev->metadev = NULL;
  dev->mode = MODE_HDL;
  dev->index = 0;

  if (!strcmp(partitionPath, "hdd0:__common")) {
    // OPL uses /OPL subfolder on __common partition
    dev->mountpoint = calloc(sizeof(char), sizeof(PFS_MOUNTPOINT) + 4);
    if (!dev->mountpoint) { free(dev); return NULL; }
    strcpy(dev->mountpoint, PFS_MOUNTPOINT);
    strcat(dev->mountpoint, "/OPL");
  } else
    dev->mountpoint = strdup(PFS_MOUNTPOINT);
  if (!dev->mountpoint) { free(dev); return NULL; }


  return dev;
}

// Attempts to mount PFS partition containing OPL files and returns DeviceModeEntry for mounted filesystem
// Note: this device entry is not added to deviceModeMap and might leak memory if not freed properly
struct DeviceMapEntry *mountPFS() {
  static char *pfsPartitions[] = {
      "hdd0:+OPL",
      "hdd0:__common",
  };

  // Try to read OPL config and get a partition name
  char *oplPartition = readOPLConfig();
  if (oplPartition) {
    if (!fileXioMount(PFS_MOUNTPOINT, oplPartition, FIO_MT_RDWR)) {
      snprintf(mountedPFSPartition, sizeof(mountedPFSPartition), "%s", oplPartition);
      struct DeviceMapEntry *dev = createMetadataEntry(oplPartition);
      free(oplPartition);
      return dev;
    }
    free(oplPartition);
  }

  // Fallback to predefined partitions
  for (int i = 0; i < sizeof(pfsPartitions) / sizeof(char *); i++) {
    if (fileXioMount(PFS_MOUNTPOINT, pfsPartitions[i], FIO_MT_RDWR)) {
      continue;
    }

    snprintf(mountedPFSPartition, sizeof(mountedPFSPartition), "%s", pfsPartitions[i]);
    return createMetadataEntry(pfsPartitions[i]);
  }

  return NULL;
}

void syncHDL() {
  fileXioDevctl("pfs:", PDIOC_CLOSEALL, NULL, 0, NULL, 0);
  fileXioSync("pfs0:", FXIO_WAIT);
}

// Initializes map entries for APA-formatted HDDs with HDL partitions
int initHDL(int deviceIdx) {
  if (deviceIdx < 0 || deviceIdx >= MAX_DEVICES) return -ENOSPC;
  char mountpoint[] = "hdd0:";
  DIR *directory;

  mountedPFSPartition[0] = '\0';
  deviceModeMap[deviceIdx].mode = MODE_NONE;

  // BDM runs first. A FAT volume on ata0 means the internal drive is
  // already online. Still try hdd0: once, but don't wait for it to spin up.
  // USB, another ATA unit, and an unidentified disk say nothing about hdd0:.
  int ataReady = 0;
  for (int i = 0; i < deviceIdx; ++i) {
    const struct DeviceMapEntry *device = &deviceModeMap[i];
    if (device->mode == MODE_ATA && device->index == 0 && device->mountpoint) {
      ataReady = 1;
      break;
    }
  }
  for (int attempts = 0; attempts < 10; attempts++) {
    directory = opendir(mountpoint);
    if (directory != NULL) {
      closedir(directory);
      break;
    }
    if (ataReady) return -ENODEV;
    sleep(1);
  }
  if (directory == NULL) {
    return -ENODEV;
  }

  // Make sure hdd0: is an APA-formatted drive
  int apaResult = checkAPAHeader();
  if (apaResult) {
    return apaResult < 0 ? apaResult : -ENODEV;
  }

  // Set device mountpoint
  deviceModeMap[deviceIdx].mode = MODE_HDL;
  deviceModeMap[deviceIdx].mountpoint = strdup(mountpoint);
  if (!deviceModeMap[deviceIdx].mountpoint) return -ENOMEM;
  deviceModeMap[deviceIdx].index = 0;
  // Set functions
  deviceModeMap[deviceIdx].scan = &findHDLTargets;
  deviceModeMap[deviceIdx].sync = &syncHDL;

  // Mount metadata partition
  deviceModeMap[deviceIdx].metadev = mountPFS();
  if (!deviceModeMap[deviceIdx].metadev) {
    return -ENODEV;
  }


  return 1;
}

//
// The following code is based on hdlfs.irx
//

typedef struct // size = 1024
{
  u32 checksum; // HDL uses 0xdeadfeed magic here
  u32 magic;
  char gamename[160];
  u8 hdl_compat_flags;
  u8 ops2l_compat_flags;
  u8 dma_type;
  u8 dma_mode;
  char startup[60];
  u32 layer1_start;
  u32 discType;
  int num_partitions;
  struct {
    u32 part_offset; // in 2048b sectors
    u32 data_start;  // in 512b sectors
    u32 part_size;   // in bytes
  } part_specs[65];
} HDLHeader;

#define HDL_GAME_DATA_OFFSET 0x100000 // Sector 0x800 in the extended attribute area.
#define HDL_FS_MAGIC 0x1337

// Scans given partition and returns new Target if partition has a valid HDL header
static Target *scanPartition(char *deviceMountpoint, char *partitionName,
                              uint32_t startSector, int *error) {
  HDLHeader header;
  *error = 0;

  // Note: The APA specification states that there is a 4KB area used for storing the partition's information, before the extended attribute area.
  unsigned headerOffset = (HDL_GAME_DATA_OFFSET + 4096) / 512;
  if (startSector > UINT32_MAX - headerOffset) return NULL;
  uint32_t lba = startSector + headerOffset;
  uint32_t nsectors = 2; // 2 * 512 = 1024 byte

  // Read HDLoader header
  hddAtaTransfer_t *args = (hddAtaTransfer_t *)&header;
  args->lba = lba;
  args->size = nsectors;
  if (fileXioDevctl(deviceMountpoint, HDIOC_READSECTOR, args, sizeof(hddAtaTransfer_t), &header, nsectors * 512) != 0) {
    *error = -EIO;
    return NULL;
  }

  if (header.checksum != 0xdeadfeed ||
      !memchr(header.gamename, '\0', sizeof(header.gamename)) ||
      !memchr(header.startup, '\0', sizeof(header.startup)) ||
      !header.gamename[0] || !header.startup[0]) {
    return NULL;
  }

  Target *title = calloc(sizeof(Target), 1);
  if (!title) { *error = -ENOMEM; return NULL; }
  title->prev = NULL;
  title->next = NULL;
  title->id = strdup(header.startup);
  title->name = strdup(header.gamename);
  // Build full path
  title->fullPath = calloc(sizeof(char), strlen(partitionName) + 5);
  if (!title->id || !title->name || !title->fullPath) {
    free(title->id); free(title->name); free(title->fullPath); free(title);
    *error = -ENOMEM;
    return NULL;
  }
  strcpy(title->fullPath, "hdl:");
  strcat(title->fullPath, partitionName);

  return title;
}

// Scans given storage device and appends valid launch candidates to TargetList
// Returns 0 if successful, non-zero if no targets were found or an error occurs
int findHDLTargets(TargetList *result, struct DeviceMapEntry *device) {
  int partial = 0;
#ifdef LUNA_ENABLE_PSXCORE
  // Scan the mounted metadata partition independently of the HDL headers.
  // The map owns the parent, not the metadata entry. Rebind before a refresh
  // can rebase the targets, keeping each full PFS path including /OPL.
  if (!device->replay && device->metadev) {
    device->metadev->rescan = device->rescan;
    int status = findISO(result, device->metadev);
    device->metadev->rescan = 0;
    if (status == -ENOMEM) return status;
    if (status && status != -ENOENT) partial = TITLE_SCAN_PARTIAL;
    for (Target *t = result->first; t; t = t->next)
      if (t->device == device->metadev) t->device = device;
  }
#endif
  // Open the drive
  int fd = fileXioDopen(device->mountpoint);
  if (fd < 0) {
    return result->total ? TITLE_SCAN_PARTIAL : -ENODEV;
  }

  iox_dirent_t dirent = {0};
  // PS2HDD Dread calls return APA partitions
  int readResult, scanError = 0;
  while ((readResult = fileXioDread(fd, &dirent)) > 0) {
    // Check partition magic and partition flag
    if (dirent.stat.mode == HDL_FS_MAGIC && (dirent.stat.attr & APA_FLAG_SUB) == 0) {
      if (!memchr(dirent.name, '\0', sizeof(dirent.name))) { scanError = -EIO; break; }
      Target *title = scanPartition(device->mountpoint, dirent.name,
                                    dirent.stat.private_5, &scanError);
      if (scanError) break;
      if (!title)
        continue;

      title->device = device;

      appendTarget(result, title);
    }
  }
  if (readResult < 0 && !scanError) scanError = -EIO;
  if (fileXioDclose(fd) < 0 && !scanError) scanError = -EIO;
  if (scanError) return scanError == -ENOMEM || !result->total ? scanError : TITLE_SCAN_PARTIAL;

  if (partial) return partial;
  if (result->total == 0)
    return -ENOENT;

  return 0;
}
