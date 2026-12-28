// LUNA 2026: all supported storage sources share one refresh lifecycle.
#include "storage.h"
#include "ui/appearance.h"
#include "ui/language.h"
#include "devices/devices.h"
#include "devices/init.h"
#include "options.h"
#include "ui/ui.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

StorageSettings STORAGE_SETTINGS;
StorageStatus STORAGE_STATUS[STORAGE_SOURCE_COUNT];
static const ModeType modes[] = {MODE_ATA, MODE_HDL, MODE_USB, MODE_MX4SIO,
                                MODE_MMCE, MODE_ILINK, MODE_UDPFS};
static const char *names[] = {"Internal HDD (exFAT)", "Internal HDD (APA / HDL)",
    "USB Storage", "MX4SIO", "MMCE", "iLink Storage", "UDPFS Network Storage"};
static char settingsPath[PATH_MAX + 1];
static int configError;
static ModeType requiredModes;
static StorageSettings pending;
static ModeType pendingScan;
static RescanPolicy pendingRescan;
static char selectedPath[PATH_MAX + 1];
static ModeType selectedMode;
static int selectedDevice, selectedView, restoreSelection;

ModeType storageSourceMode(int index) { return modes[index]; }
const char *storageSourceName(int index) { return lunaText(names[index]); }

const char *storageVMCRoot(const struct DeviceMapEntry *device) {
  if (!device || !(STORAGE_SETTINGS.enabled & device->mode)) return NULL;
  switch (device->mode) {
  case MODE_ATA: case MODE_USB: case MODE_MX4SIO: case MODE_ILINK:
    return device->mountpoint;
  case MODE_HDL:
    return device->metadev ? device->metadev->mountpoint : NULL;
  default:
    return NULL; // MMCE switches cards in hardware; UDPFS has no file VMC UI.
  }
}

int storagePS2SharedCardPath(const struct DeviceMapEntry *device, int slot, char *path, size_t size) {
  const char *root = storageVMCRoot(device);
  if (!root || !*root || slot < 0 || slot > 1) return -EINVAL;
  int length = snprintf(path, size, "%s%sVMC/Shared_slot%d.bin", root,
                        root[strlen(root) - 1] == '/' ? "" : "/", slot + 1);
  return length < 0 || (size_t)length >= size ? -ENAMETOOLONG : 0;
}

const char *storageVMCRelativePath(const struct DeviceMapEntry *device,
                                 const char *path) {
  if (!device || !path) return path;
  if (device->metadev) device = device->metadev;
  if (!device->mountpoint) return path;
  size_t length = strlen(device->mountpoint);
  if (length && device->mountpoint[length - 1] == '/') length--;
  if (!strncmp(path, device->mountpoint, length) &&
      (path[length] == '/' || path[length] == '\\')) return path + length;
  return path;
}

void storageProtectRuntime(const char *path) {
  // A runtime found on a library drive must remain readable after driver resets.
  if (!strncmp(path, "pfs", 3)) requiredModes |= MODE_HDL;
  else if (!strncmp(path, "mmce", 4)) requiredModes |= MODE_MMCE;
  else for (int i = 0; i < MAX_DEVICES; i++) {
    const char *mount = deviceModeMap[i].mountpoint;
    if (mount && !strncmp(path, mount, strlen(mount))) {
      requiredModes |= deviceModeMap[i].mode;
      break;
    }
  }
}

int storageValidIP(const char *ip) {
  unsigned a, b, c, d;
  char extra;
  if (ip[0] == '\0') return 1; // Use memory-card IPCONFIG.DAT.
  for (const char *p = ip; *p; p++)
    if ((*p < '0' || *p > '9') && *p != '.') return 0;
  return sscanf(ip, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) == 4 &&
         a <= 255 && b <= 255 && c <= 255 && d <= 255 &&
         a != 0 && a < 224 && !(a == 255 && b == 255 && c == 255 && d == 255);
}

int storageValidSettings(const StorageSettings *settings) {
  return !(settings->enabled & ~STORAGE_SUPPORTED) &&
      !((settings->enabled & MODE_MX4SIO) && (settings->enabled & MODE_MMCE)) &&
      storageValidIP(settings->ip) &&
      settings->mmceMode <= MMCE_PER_GAME &&
      settings->mmceCard <= MMCE_MAX_CARD &&
      (settings->mmceMode != MMCE_SHARED || (settings->mmceCard && settings->mmceChannel)) &&
      settings->ps1CardDefault <= LUNA_PS1_SLOT1_MMCE && settings->ps2VirtualCards <= 1;
}

int storageRequiredConflict(const StorageSettings *settings) {
  return ((settings->enabled & MODE_MX4SIO) && (requiredModes & MODE_MMCE)) ||
         ((settings->enabled & MODE_MMCE) && (requiredModes & MODE_MX4SIO));
}

static unsigned cardNumber(const char *s, unsigned max) {
  unsigned n = 0;
  for (; *s; ++s) {
    if (*s < '0' || *s > '9') return 0;
    n = n * 10 + (*s - '0');
    if (n > max) return 0;
  }
  return n;
}

static void copyCardSettings(const StorageSettings *from) {
  STORAGE_SETTINGS.mmceMode = from->mmceMode;
  STORAGE_SETTINGS.mmceCard = from->mmceCard;
  STORAGE_SETTINGS.mmceChannel = from->mmceChannel;
  STORAGE_SETTINGS.ps1CardDefault = from->ps1CardDefault;
  STORAGE_SETTINGS.ps2VirtualCards = from->ps2VirtualCards;
}

int storageConfigError(void) { return configError; }

const char *storageConfigProblem(void) {
  if (configError == -EIO) return "Cannot read storage.cfg. Check the boot drive and restart.";
  return configError ? "Invalid storage.cfg. Review and apply Storage Devices settings." : NULL;
}

// Fixed length avoids stale tails on drivers that don't truncate a shorter write.
// Older readers accept the version anywhere and ignore the checksum comment.
#define SETTINGS_VERSION "LUNA_STORAGE_1"
enum { SETTINGS_BODY = 168, SETTINGS_SIZE = SETTINGS_BODY + sizeof("#00000000\n" SETTINGS_VERSION "\n") - 1 };

static void settingsFooter(char *footer, const char *bytes) {
  snprintf(footer, SETTINGS_SIZE - SETTINGS_BODY + 1, "#%08x\n" SETTINGS_VERSION "\n",
           (unsigned)configChecksum(2166136261U, bytes, SETTINGS_BODY));
}

static int readSettings(const char *path, StorageSettings *saved, const char *expected) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    // The SDK's stat wrapper can turn I/O errors into ENOENT. Only drivers
    // with ambiguous OPEN errors need a separate absence check.
    int missing = !strncmp(path, "mass", 4) || !strncmp(path, "mmce", 4)
                    ? configFileMissing(path) : errno == ENOENT;
    return missing ? -ENOENT : -EIO;
  }
  char bytes[512];
  size_t length = fread(bytes, 1, sizeof(bytes), file);
  int bad = ferror(file);
  if (fclose(file) || bad) return -EIO;
  if (expected)
    return length == SETTINGS_SIZE && !memcmp(bytes, expected, length) ? 0 : -EIO;
  if (length == sizeof(bytes) || memchr(bytes, 0, length)) return -EINVAL;
  bytes[length] = 0;
  // Check completeness before interpreting a cut through a Shared card number.
  if (strncmp(bytes, SETTINGS_VERSION, sizeof(SETTINGS_VERSION) - 1)) {
    char footer[SETTINGS_SIZE - SETTINGS_BODY + 1];
    if (length != SETTINGS_SIZE) return -EINVAL;
    settingsFooter(footer, bytes);
    if (strcmp(bytes + SETTINGS_BODY, footer)) return -EINVAL;
  }
  memset(saved, 0, sizeof(*saved));
  saved->mmceCard = saved->mmceChannel = 1;
  int explicitMode = 0, legacy = 0, badCard = 0, seenCard = 0, seenChannel = 0;
  char *next;
  unsigned mask;
  char extra;
  int version = 0, haveMask = 0, haveIP = 0, invalid = 0;
  for (char *line = strtok_r(bytes, "\r\n", &next); line; line = strtok_r(NULL, "\r\n", &next)) {
    if (!strcmp(line, SETTINGS_VERSION)) version = 1;
    else if (!strncmp(line, "enabled=", 8)) {
      if (haveMask || sscanf(line, "enabled=%u%c", &mask, &extra) != 1) return -EINVAL;
      saved->enabled = mask;
      haveMask = 1;
    } else if (!strncmp(line, "mmce_gameid=", 12)) {
      if (!strcmp(line + 12, "0") || !strcmp(line + 12, "1"))
        legacy = line[12] == '1';
      else invalid = 1;
    } else if (!strncmp(line, "mmce_mode=", 10)) {
      if (explicitMode++) badCard = 1;
      if (!strcmp(line + 10, "shared")) saved->mmceMode = MMCE_SHARED;
      else if (!strcmp(line + 10, "per_game")) saved->mmceMode = MMCE_PER_GAME;
      else if (strcmp(line + 10, "disabled")) badCard = 1;
    } else if (!strncmp(line, "mmce_card=", 10)) {
      saved->mmceCard = cardNumber(line + 10, MMCE_MAX_CARD);
      if (!saved->mmceCard || seenCard++) badCard = 1;
    } else if (!strncmp(line, "mmce_channel=", 13)) {
      saved->mmceChannel = cardNumber(line + 13, MMCE_MAX_CHANNEL);
      if (!saved->mmceChannel || seenChannel++) badCard = 1;
    } else if (!strncmp(line, "ps1_card=", 9)) {
      const char *value = line + 9;
      if (!strcmp(value, "physical")) saved->ps1CardDefault = LUNA_PS1_SLOT1_PHYSICAL;
      else if (!strcmp(value, "mmce")) saved->ps1CardDefault = LUNA_PS1_SLOT1_MMCE;
      else if (!strcmp(value, "virtual")) saved->ps1CardDefault = LUNA_PS1_SLOT1_VIRTUAL;
      else invalid = 1;
    } else if (!strncmp(line, "ps2_card=", 9)) {
      const char *value = line + 9;
      if (!strcmp(value, "virtual")) saved->ps2VirtualCards = 1;
      else if (!strcmp(value, "physical")) saved->ps2VirtualCards = 0;
      else invalid = 1;
    } else if (!strncmp(line, "ip=", 3)) {
      if (haveIP || strlen(line + 3) >= sizeof(saved->ip)) return -EINVAL;
      haveIP = 1;
      strcpy(saved->ip, line + 3);
    }
  }
  if (!explicitMode && legacy) saved->mmceMode = MMCE_PER_GAME;
  // An invalid shared address must never turn into a physical Boot Card launch.
  if (badCard) return -ERANGE;
  // Even the earliest writer included ip=, which may legitimately be empty.
  return !invalid && version && haveMask && haveIP && storageValidSettings(saved) ? 0 : -EINVAL;
}

static int writeSettings(const char *path, const StorageSettings *settings, char *bytes) {
  static const char *const ps1Cards[] = {"virtual", "physical", "mmce"};
  int n = snprintf(bytes, SETTINGS_BODY, "enabled=%u\nip=%s\nmmce_gameid=%d\nmmce_mode=%s\nmmce_card=%u\nmmce_channel=%u\nps1_card=%s\nps2_card=%s\n",
                    (unsigned)settings->enabled, settings->ip, settings->mmceMode == MMCE_PER_GAME,
                    settings->mmceMode == MMCE_SHARED ? "shared" :
                    settings->mmceMode == MMCE_PER_GAME ? "per_game" : "disabled",
                    settings->mmceCard ? (unsigned)settings->mmceCard : 1u,
                    settings->mmceChannel ? (unsigned)settings->mmceChannel : 1u,
                    ps1Cards[settings->ps1CardDefault], settings->ps2VirtualCards ? "virtual" : "physical");
  if (n < 0 || n >= SETTINGS_BODY) return -EINVAL;
  memset(bytes + n, ' ', SETTINGS_BODY - n);
  bytes[SETTINGS_BODY - 1] = '\n';
  settingsFooter(bytes + SETTINGS_BODY, bytes);
  FILE *file = fopen(path, "wb");
  if (!file) return -EIO;
  int bad = fwrite(bytes, 1, SETTINGS_SIZE, file) != SETTINGS_SIZE;
  if (fclose(file) || bad) return -EIO;
  return readSettings(path, NULL, bytes);
}

// Only missing or incomplete records allow recovery. Never guess after a
// failed read or replace an explicitly invalid Shared address with another.
static int loadSettings(StorageSettings *saved, const char *backup, int *primary) {
  int result = readSettings(settingsPath, saved, NULL);
  *primary = !result;
  if (result != -ENOENT && result != -EINVAL) return result;
  int previous = readSettings(backup, saved, NULL);
  return previous == -ENOENT ? result : previous;
}

void storageConfigure(const char *directory, ModeType defaults, ModeType required,
                      int useSavedSources) {
  configError = 0;
  requiredModes = required;
  STORAGE_SETTINGS.mmceMode = MMCE_DISABLED;
  STORAGE_SETTINGS.mmceCard = STORAGE_SETTINGS.mmceChannel = 1;
  STORAGE_SETTINGS.ps1CardDefault = LUNA_PS1_SLOT1_VIRTUAL;
  STORAGE_SETTINGS.ps2VirtualCards = 0;
  STORAGE_SETTINGS.enabled = defaults & STORAGE_SUPPORTED;
  snprintf(STORAGE_SETTINGS.ip, sizeof(STORAGE_SETTINGS.ip), "%s", LAUNCHER_OPTIONS.udpfsIp);
  if ((STORAGE_SETTINGS.enabled & MODE_MX4SIO) && (STORAGE_SETTINGS.enabled & MODE_MMCE))
    STORAGE_SETTINGS.enabled &= ~MODE_MMCE;
  if (required & MODE_MX4SIO) STORAGE_SETTINGS.enabled &= ~MODE_MMCE;
  if (required & MODE_MMCE) STORAGE_SETTINGS.enabled &= ~MODE_MX4SIO;
  settingsPath[0] = '\0';
  if (directory && directory[0]) {
    int n = snprintf(settingsPath, sizeof(settingsPath), "%s%sstorage.cfg", directory,
                     directory[strlen(directory) - 1] == '/' ? "" : "/");
    if (n < 0 || (size_t)n >= sizeof(settingsPath)) settingsPath[0] = '\0';
  }
  if (!settingsPath[0]) { configError = -EIO; return; }
  StorageSettings saved = {0};
  char backup[PATH_MAX + 8];
  snprintf(backup, sizeof(backup), "%s.bak", settingsPath);
  int primary;
  int result = loadSettings(&saved, backup, &primary);
  if (result == -ERANGE) {
    STORAGE_SETTINGS.mmceMode = MMCE_SHARED;
    STORAGE_SETTINGS.mmceCard = 0; // Block PS2 launches until corrected in Storage.
  } else if (!result) {
    // Command-line storage overrides leave the independent card preference in effect.
    if (useSavedSources && !storageRequiredConflict(&saved)) STORAGE_SETTINGS = saved;
    else copyCardSettings(&saved);
  } else if (result != -ENOENT) configError = result;
  snprintf(LAUNCHER_OPTIONS.udpfsIp, sizeof(LAUNCHER_OPTIONS.udpfsIp), "%s", STORAGE_SETTINGS.ip);
}

// Keep legacy conflicts readable so either preference can be corrected in the UI.
int storageCardConflict(const StorageSettings *settings) {
  return settings->mmceMode == MMCE_SHARED && settings->ps2VirtualCards;
}

static int saveSettings(const StorageSettings *requested, int cardsOnly) {
  if (configError == -EIO || (cardsOnly && configError)) return configError;
  if (!settingsPath[0]) return -EROFS;
  char backup[PATH_MAX + 8], temp[PATH_MAX + 8], bytes[SETTINGS_SIZE + 1];
  snprintf(backup, sizeof(backup), "%s.bak", settingsPath);
  snprintf(temp, sizeof(temp), "%s.tmp", settingsPath);
  StorageSettings previous;
  int primary;
  int result = loadSettings(&previous, backup, &primary);
  if (result == -EIO) return result;
  StorageSettings settings = *requested;
  if (cardsOnly && result != -ENOENT) {
    if (result) return result;
    settings = previous;
    settings.ps1CardDefault = requested->ps1CardDefault;
    settings.ps2VirtualCards = requested->ps2VirtualCards;
  }
  if (!storageValidSettings(&settings) || (!cardsOnly && storageRequiredConflict(&settings)) ||
      storageCardConflict(&settings)) return -EINVAL;
  // Never rewrite the only good copy, or synthesize one from runtime overrides.
  if (primary && writeSettings(backup, &previous, bytes)) return -EIO;
  if (writeSettings(temp, &settings, bytes)) { remove(temp); return -EIO; }
  // Existing helper supports drivers (including MC) without replace-by-rename.
  result = commitConfigFile(temp, settingsPath);
  if (result || readSettings(settingsPath, NULL, bytes)) return -EIO;
  remove(backup);
  configError = 0;
  // A failed library refresh must not undo a successfully saved card preference.
  copyCardSettings(requested);
  return 0;
}

int storageSave(const StorageSettings *settings) { return saveSettings(settings, 0); }

int storageSaveCardDefaults(const StorageSettings *settings) { return saveSettings(settings, 1); }

int storageNeedsRestart(const StorageSettings *settings) {
  return ((settings->enabled ^ STORAGE_SETTINGS.enabled) & MODE_MX4SIO) ||
         strcmp(settings->ip, STORAGE_SETTINGS.ip);
}

static int requestScan(const StorageSettings *settings, ModeType scan, RescanPolicy rescan) {
  if (!storageValidSettings(settings) || storageRequiredConflict(settings)) return -EINVAL;
  pending = *settings;
  pendingScan = scan & settings->enabled;
  pendingScan |= settings->enabled & ~STORAGE_SETTINGS.enabled;
  pendingRescan = rescan;
  return 0;
}

int storageRequest(const StorageSettings *settings, ModeType scan) {
  return requestScan(settings, scan, RESCAN_VCD_IDS);
}

int storageRequestRescan(const StorageSettings *settings, ModeType scan) {
  return requestScan(settings, scan, RESCAN_ALL_IDS);
}

static struct DeviceMapEntry *matchDevice(struct DeviceMapEntry *old) {
  for (int i = 0; i < MAX_DEVICES; i++)
    if (deviceModeMap[i].mountpoint && deviceModeMap[i].mode == old->mode &&
        deviceModeMap[i].index == old->index &&
        !strcmp(deviceModeMap[i].mountpoint, old->mountpoint)) return &deviceModeMap[i];
  for (int i = 0; i < MAX_DEVICES; i++)
    if (deviceModeMap[i].mountpoint && deviceModeMap[i].mode == old->mode &&
        deviceModeMap[i].index == old->index &&
        !strncmp(deviceModeMap[i].mountpoint, "mass", 4) &&
        !strncmp(old->mountpoint, "mass", 4)) return &deviceModeMap[i];
  return NULL;
}

static void mergeTitles(TargetList *destination, TargetList *source) {
  if (source->first) {
    source->first->prev = destination->last;
    if (destination->last) destination->last->next = source->first;
    else destination->first = source->first;
    destination->last = source->last;
    destination->total += source->total;
  }
  free(source->byIndex);
  free(source);
}

// Temporary, per-volume index for partial refreshes. A playlist claims its
// members case-insensitively, but ordinary paths must match exactly by platform.
enum { SCAN_MEMBER = TARGET_PS1 + 1, SCAN_SAVED_KEY, SCAN_SAVED_MEMBER };
typedef struct {
  const char *path;
  unsigned kind;
} ScanKey;
typedef struct {
  ScanKey *keys;
  size_t mask;
} ScanIndex;

static const char *scanPath(const Target *target) {
  int offset = getRelativePathIdx(target->fullPath);
  return target->fullPath + (offset < 0 ? 0 : offset);
}

static ScanKey *scanSlot(const ScanIndex *index, const char *path, unsigned kind) {
  const int member = kind == SCAN_MEMBER || kind == SCAN_SAVED_MEMBER;
  uint32_t hash = 2166136261u ^ kind;
  for (const unsigned char *p = (const unsigned char *)path; *p; ++p)
    hash = (hash ^ (member ? tolower(*p) : *p)) * 16777619u;
  for (size_t i = hash & index->mask;; i = (i + 1) & index->mask) {
    ScanKey *key = &index->keys[i];
    if (!key->path || (key->kind == kind && !(member ?
        strcasecmp(key->path, path) : strcmp(key->path, path)))) return key;
  }
}

static void indexScannedTarget(const ScanIndex *index, const Target *target) {
  const char *path = scanPath(target);
  *scanSlot(index, path, target->platform) = (ScanKey){path, target->platform};
  // Even a saved order with a missing member takes precedence over a
  // cached automatic group. Only valid sets can hide individual images.
  if (target->discs && !target->discs->automatic) {
    const char *key = target->discs->key;
    if (*key) *scanSlot(index, key, SCAN_SAVED_KEY) = (ScanKey){key, SCAN_SAVED_KEY};
    for (unsigned i = 0; i < target->discs->count; i++) {
      const char *member = target->discs->paths[i];
      *scanSlot(index, member, SCAN_SAVED_MEMBER) = (ScanKey){member, SCAN_SAVED_MEMBER};
    }
  }
  if (target->discs && !target->discs->error[0])
    for (unsigned i = 0; i < target->discs->count; i++) {
      const char *member = target->discs->paths[i];
      *scanSlot(index, member, SCAN_MEMBER) = (ScanKey){member, SCAN_MEMBER};
    }
}

static ScanIndex partialScanIndex(const TargetList *fresh, const TargetList *previous) {
  // Include room for every possible retained title. Entries borrow the
  // final paths, including any rewritten after a device was renumbered.
  size_t count = 0;
  const TargetList *lists[] = {fresh, previous};
  for (int i = 0; i < 2; i++)
    for (Target *t = lists[i]->first; t; t = t->next) {
      count++;
      // A saved order also inserts a key and one claim per member, even
      // for a broken playlist. A missed lookup needs an unused hash slot.
      if (t->discs && !t->discs->automatic)
        count += (t->discs->key[0] != 0) + t->discs->count;
      if (t->discs && !t->discs->error[0]) count += t->discs->count;
    }
  size_t capacity = 16;
  while (capacity < count + count / 2) capacity *= 2;
  ScanIndex index = {calloc(capacity, sizeof(ScanKey)), capacity - 1};
  if (index.keys)
    for (Target *t = fresh->first; t; t = t->next) indexScannedTarget(&index, t);
  return index;
}

static int hasScannedTarget(const TargetList *list, const ScanIndex *index, const Target *old) {
  const char *path = scanPath(old);
  if (index->keys) {
    if (old->platform == TARGET_PS1 && old->discs && old->discs->automatic) {
      if (scanSlot(index, old->discs->key, SCAN_SAVED_KEY)->path) return 1;
      for (unsigned i = 0; i < old->discs->count; ++i)
        if (scanSlot(index, old->discs->paths[i], SCAN_SAVED_MEMBER)->path) return 1;
    }
    return scanSlot(index, path, old->platform)->path ||
        (old->platform == TARGET_PS1 && !old->discs && scanSlot(index, path, SCAN_MEMBER)->path);
  }
  // Allocation failure must not change which games survive a partial scan.
  for (Target *t = list->first; t; t = t->next) {
    if (t->platform == old->platform && !strcmp(scanPath(t), path)) return 1;
    // A saved override uses an M3U path, while the cached automatic entry
    // uses Disc 1's path. Do not restore the old order on a partial rescan.
    if (old->platform == TARGET_PS1 && old->discs && old->discs->automatic &&
        t->discs && !t->discs->automatic) {
      if (!strcmp(t->discs->key, old->discs->key)) return 1;
      for (unsigned i = 0; i < t->discs->count; ++i)
        for (unsigned j = 0; j < old->discs->count; ++j)
          if (!strcasecmp(t->discs->paths[i], old->discs->paths[j])) return 1;
    }
    // A newly discovered valid playlist already represents its member images.
    if (old->platform == TARGET_PS1 && !old->discs && t->discs &&
        !t->discs->error[0])
      for (unsigned i = 0; i < t->discs->count; i++)
        if (!strcasecmp(t->discs->paths[i], path)) return 1;
  }
  return 0;
}

typedef enum { SCAN_LIBRARY, SCAN_FAVORITE, SCAN_REPLAY } ScanPurpose;

static TargetList *scanTitles(TargetList *previous, ScanPurpose purpose) {
  // Consume the request once, even if allocating the new list fails.
  RescanPolicy request = pendingRescan;
  pendingRescan = RESCAN_NONE;
  ScanIndex index = {0};
  TargetList *next = calloc(1, sizeof(*next));
  if (!next) return NULL;
  int refreshError = -ENOMEM;
  StorageSettings desired = request ? pending : STORAGE_SETTINGS;
  ModeType scan = request ? pendingScan : desired.enabled;
  int restart = request && storageNeedsRestart(&desired);
  if (restart) scan = desired.enabled;
  ModeType wanted = desired.enabled | requiredModes | MODE_BASIC;
  // Startup already discovered drives to locate Neutrino. Reuse a successful
  // map while its drivers are unchanged, including any mounted PFS metadata.
  // Explicit rescans, missing drivers, empty maps and discovery errors retry normally.
  int reuseInitialMap = previous == NULL && !request &&
      deviceModeMap[0].mountpoint != NULL && !deviceDiscoveryFailures() &&
      (LAUNCHER_OPTIONS.mode & wanted) == wanted;
  struct DeviceMapEntry oldMap[MAX_DEVICES] = {0};
  StorageStatus previousStatus[STORAGE_SOURCE_COUNT];
  memcpy(previousStatus, STORAGE_STATUS, sizeof(previousStatus));
  ModeType failed = MODE_NONE;
  if (!reuseInitialMap) {
    // Only the first scan with unchanged mounts can reuse the splash settings.
    resetAppearanceCache();
    syncDeviceMap();
    memcpy(oldMap, deviceModeMap, sizeof(oldMap));
    // The old map owns its allocations until the replacement is ready.
    if (previous)
      for (Target *t = previous->first; t; t = t->next)
        t->device = &oldMap[t->device - deviceModeMap];
    memset(deviceModeMap, 0, sizeof(oldMap));
    snprintf(LAUNCHER_OPTIONS.udpfsIp, sizeof(LAUNCHER_OPTIONS.udpfsIp), "%s", desired.ip);
    if ((desired.enabled & MODE_UDPFS) && !desired.ip[0]) parseIPConfig();
    failed = initStorageModules(wanted, restart);
    ModeType loaded = LAUNCHER_OPTIONS.mode;
    // Disabled library sources must not incur device readiness probes.
    LAUNCHER_OPTIONS.mode = wanted & ~failed;
    initDeviceMap();
    LAUNCHER_OPTIONS.mode = loaded;
    failed |= deviceDiscoveryFailures();
  }
  if (previous && (failed & desired.enabled)) {
    refreshError = -EIO;
    goto fail;
  }
  memset(STORAGE_STATUS, 0, sizeof(STORAGE_STATUS));
  for (int s = 0; s < STORAGE_SOURCE_COUNT; s++) {
    ModeType mode = modes[s];
    if (!(desired.enabled & mode)) continue;
    STORAGE_STATUS[s].error = (failed & mode) ? -EIO : 0;
    if (!(scan & mode) && !STORAGE_STATUS[s].error) {
      STORAGE_STATUS[s].error = previousStatus[s].error;
      STORAGE_STATUS[s].incomplete = previousStatus[s].incomplete;
    }
    for (int i = 0; i < MAX_DEVICES; i++) {
      struct DeviceMapEntry *dev = &deviceModeMap[i];
      if (!dev->mountpoint || dev->mode != mode || !dev->scan) continue;
      STORAGE_STATUS[s].devices++;
      TargetList *part = calloc(1, sizeof(*part));
      if (!part) goto fail;
      int result = 0;
      if (scan & mode) {
        dev->rescan = request ? request : (previous ? RESCAN_VCD_IDS : RESCAN_NONE);
        dev->replay = purpose == SCAN_REPLAY;
        result = dev->scan(part, dev);
        dev->rescan = dev->replay = 0;
      }
      if (result == -ENOMEM) { freeTargetList(part); goto fail; }
      if (result == TITLE_SCAN_PARTIAL) STORAGE_STATUS[s].incomplete = 1;
      if (!(scan & mode) || (result && result != -ENOENT)) {
        if (result < 0) {
          freeTargetList(part);
          part = calloc(1, sizeof(*part));
          if (!part) goto fail;
          STORAGE_STATUS[s].error = result;
        }
        if (previous && result == TITLE_SCAN_PARTIAL) index = partialScanIndex(part, previous);
        if (previous) for (Target *t = previous->first; t; t = t->next) {
          if (matchDevice(t->device) != dev) continue;
          // Prefer freshly read metadata; keep missing old entries until a
          // complete rescan can establish whether they were actually removed.
          if (result == TITLE_SCAN_PARTIAL && hasScannedTarget(part, &index, t)) continue;
          Target *copy = copyTarget(t);
          if (!copy && index.keys) {
            free(index.keys);
            index.keys = NULL;
            copy = copyTarget(t);
          }
          if (!copy) { freeTargetList(part); goto fail; }
          copy->device = dev;
          int relative = getRelativePathIdx(t->fullPath);
          if (relative >= 0 && strcmp(t->device->mountpoint, dev->mountpoint)) {
            char path[PATH_MAX + 1];
            int length = snprintf(path, sizeof(path), "%s%s", dev->mountpoint,
                                   t->fullPath + relative);
            if (length < 0 || (size_t)length >= sizeof(path)) {
              free(copy->fullPath); free(copy->name); free(copy->id); free(copy->discs); free(copy);
              freeTargetList(part);
              refreshError = -ENAMETOOLONG;
              goto fail;
            }
            free(copy->fullPath);
            copy->fullPath = strdup(path);
            if (!copy->fullPath) {
              free(copy->name); free(copy->id); free(copy->discs); free(copy);
              freeTargetList(part); goto fail;
            }
          }
          appendTarget(part, copy);
          if (index.keys) indexScannedTarget(&index, copy);
        }
        free(index.keys);
        index.keys = NULL;
      }
      STORAGE_STATUS[s].games += part->total;
      mergeTitles(next, part);
    }
  }
  if (purpose == SCAN_LIBRARY) {
    refreshError = sortTargetList(next);
    if (refreshError) goto fail;
  }
  STORAGE_SETTINGS = desired;
  if (previous) freeTargetList(previous);
  if (!reuseInitialMap) freeDeviceMapEntries(oldMap);
  return next;
fail:
  free(index.keys);
  freeTargetList(next);
  if (!reuseInitialMap) {
    freeDeviceMapEntries(deviceModeMap);
    memcpy(deviceModeMap, oldMap, sizeof(oldMap));
    if (previous) for (Target *t = previous->first; t; t = t->next)
      t->device = &deviceModeMap[t->device - oldMap];
  }
  for (int s = 0; s < STORAGE_SOURCE_COUNT; s++) {
    STORAGE_STATUS[s] = previousStatus[s];
    if (desired.enabled & modes[s]) STORAGE_STATUS[s].error = refreshError;
  }
  return NULL;
}

TargetList *storageRefresh(TargetList *previous) {
  return scanTitles(previous, SCAN_LIBRARY);
}

TargetList *storageScanForLaunch(void) {
  return scanTitles(NULL, SCAN_FAVORITE);
}

TargetList *storageScanForReplay(void) {
  return scanTitles(NULL, SCAN_REPLAY);
}

void storageRememberSelection(Target *target, int view) {
  restoreSelection = target != NULL;
  if (!target) return;
  int relative = getRelativePathIdx(target->fullPath);
  snprintf(selectedPath, sizeof(selectedPath), "%s", target->fullPath + (relative < 0 ? 0 : relative));
  selectedMode = target->device->mode;
  selectedDevice = target->device->index;
  selectedView = view;
}

int storageRestoreSelection(TargetList *titles, int *view) {
  if (!restoreSelection) return -1;
  restoreSelection = 0;
  *view = selectedView;
  for (Target *t = titles->first; t; t = t->next) {
    int relative = getRelativePathIdx(t->fullPath);
    if (t->device->mode == selectedMode && t->device->index == selectedDevice &&
        !strcmp(t->fullPath + (relative < 0 ? 0 : relative), selectedPath)) return t->idx;
  }
  return -1;
}
