// Implements titleScanFunc for file-based devices (MMCE, BDM)
// LUNA 2026
#include "common.h"
#include "devices/devices.h"
#include "ui/ui.h"
#include "options.h"
#include "devices/title_id.h"
#ifdef LUNA_ENABLE_PSXCORE
#include "luna_psxcore_library.h"
#include "luna_psxcore_discset.h"
#include "luna_psx_storage.h"
#include "psxcore_cue.h"
#include "psxcore_vcd.h"
#endif
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <ps2sdkapi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#if defined(LUNA_ENABLE_PSXCORE) && defined(_EE)
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#define VCD_DIRECTORY_STAMPS
#endif

typedef struct VcdCatalog VcdCatalog;
#ifdef LUNA_ENABLE_PSXCORE
#include "ps1_catalog.inc"
#endif

// EE readdir drops the size and timestamp which BDM already returned.
// Read those entries directly on PS1-capable volumes only.
typedef struct {
  DIR *stream;
#ifdef VCD_DIRECTORY_STAMPS
  int fd;
  iox_dirent_t row;
#endif
} IsoDirectory;

static int openIsoDir(IsoDirectory *dir, const char *path, VcdCatalog *catalog) {
#ifdef VCD_DIRECTORY_STAMPS
  if (catalog && !catalog->disabled) {
    // fileXioDopen copies into a fixed 512-byte RPC pathname.
    if (strlen(path) >= 512) return -1;
    dir->stream = NULL;
    dir->fd = fileXioDopen(!strcmp(path, "pfs0:") ? "pfs0:/" : path);
    return dir->fd < 0 ? -1 : 0;
  }
#else
  (void)catalog;
#endif
  dir->stream = opendir(path);
  return dir->stream ? 0 : -1;
}

static int closeIsoDir(IsoDirectory *dir) {
#ifdef VCD_DIRECTORY_STAMPS
  if (!dir->stream) return fileXioDclose(dir->fd);
#endif
  return closedir(dir->stream);
}

static int readIsoDir(IsoDirectory *dir, const char **name, int *type) {
#ifdef VCD_DIRECTORY_STAMPS
  if (!dir->stream) {
    memset(&dir->row, 0, sizeof(dir->row));
    int result = fileXioDread(dir->fd, &dir->row);
    if (result <= 0) return result;
    dir->row.name[sizeof(dir->row.name) - 1] = 0;
    *name = dir->row.name;
    *type = FIO_S_ISDIR(dir->row.stat.mode) ? DT_DIR :
            FIO_S_ISREG(dir->row.stat.mode) ? DT_REG : DT_UNKNOWN;
    return 1;
  }
#endif
  errno = 0;
  struct dirent *entry = readdir(dir->stream);
  if (!entry) return errno ? -1 : 0;
  *name = entry->d_name;
  *type = entry->d_type;
  return 1;
}

#ifdef LUNA_ENABLE_PSXCORE
static VcdStamp vcdStamp(const IsoDirectory *dir, const char *path) {
  VcdStamp stamp = {0};
#ifdef VCD_DIRECTORY_STAMPS
  (void)path;
  const iox_stat_t *st = &dir->row.stat;
  const unsigned char *m = st->mtime;
  unsigned year = m[6] | ((unsigned)m[7] << 8);
  if (!FIO_S_ISREG(st->mode) || st->hisize || st->size > INT32_MAX ||
      year < 1980 || year > 2107 || !m[5] || m[5] > 12 || !m[4] || m[4] > 31 ||
      m[3] > 23 || m[2] > 59 || m[1] > 59) return stamp;
  stamp.bytes = st->size;
  memcpy(stamp.modified, m, sizeof(stamp.modified));
#else
  (void)dir;
  struct stat st;
  if (stat(path, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
      st.st_size > INT32_MAX || st.st_mtime <= 0) return stamp;
  stamp.bytes = st.st_size;
  uint64_t modified = st.st_mtime;
  memcpy(stamp.modified, &modified, sizeof(modified));
#endif
  return stamp;
}
#endif

typedef struct {
  char titleID[12];
  char *fullPath;
} CacheEntry;

typedef struct TitleIDCache {
  int total;           // Total number of elements in cache
  int next;            // Next discovery-order entry, or -1 after sorting
  CacheEntry *entries; // Pointer to cache entry array
} TitleIDCache;

static int _findISO(IsoDirectory *directory, TargetList *result, struct DeviceMapEntry *device,
                    const char *path, VcdCatalog *catalog);
int processTitleID(TargetList *result, struct DeviceMapEntry *device, int completeScan);

int storeTitleIDCache(TargetList *list, struct DeviceMapEntry *device);
int loadTitleIDCache(TitleIDCache *cache, struct DeviceMapEntry *device);
char *getCachedTitleID(char *fullPath, TitleIDCache *cache);
void freeTitleCache(TitleIDCache *cache);

// Directories to skip when browsing for ISOs
const char *ignoredDirs[] = {
    "nhddl", "neutrino", "APPS", "ART", "CFG", "CHT", "LNG", "THM", "VMC", "XEBPLUS", "MemoryCards", "bbnl",
};

// Used by _findISO to limit recursion depth
#define MAX_SCAN_DEPTH 6
static int curRecursionLevel = 1;

// Scans given storage device and appends valid launch candidates to TargetList
// Keep usable games when a folder or image cannot be read.
int findISO(TargetList *result, struct DeviceMapEntry *device) {
  IsoDirectory directory;

  if (device->mode == MODE_NONE || device->mountpoint == NULL)
    return -ENODEV;

  curRecursionLevel = 1; // Reset recursion level
  VcdCatalog *catalog = NULL;
#ifdef LUNA_ENABLE_PSXCORE
  VcdCatalog vcds = {0};
  if (!device->replay && ps1Volume(device)) {
    catalog = &vcds;
    // The cache is optional. These drivers cannot publish it by rename.
    vcds.disabled = device->mode == MODE_UDPFS || device->mode == MODE_MMCE;
  }
#endif
  if (openIsoDir(&directory, device->mountpoint, catalog)) {
    uiSplashError("ERROR: Can't open %s\n", device->mountpoint);
    return -EIO;
  }

  int scanResult = _findISO(&directory, result, device, device->mountpoint, catalog);
  // PS2SDK can return the closed descriptor on success; only negatives fail.
  if (closeIsoDir(&directory) < 0 && !scanResult)
    scanResult = TITLE_SCAN_PARTIAL;
  int metadataResult = 0;
#ifdef LUNA_ENABLE_PSXCORE
  if (catalog && scanResult >= 0) {
    metadataResult = resolveVcdCatalog(&vcds, result, device);
    if (metadataResult) scanResult = metadataResult;
  }
#endif
  if (scanResult >= 0 && result->total) {
    metadataResult = processTitleID(result, device, scanResult == 0);
    if (metadataResult) scanResult = metadataResult;
  }
#ifdef LUNA_ENABLE_PSXCORE
  if (vcds.dirty && !scanResult) storeVcdCatalog(&vcds, device->mountpoint);
  free(vcds.items);
#endif
  if (scanResult < 0) return scanResult;
  if (!result->total) return scanResult ? scanResult : -ENOENT;
#ifdef LUNA_ENABLE_PSXCORE
  if (catalog) {
    metadataResult = lunaPsxGroupTargets(result, scanResult == 0);
    if (metadataResult) return metadataResult;
  }
#endif

  if (result->first == NULL) {
    return scanResult ? scanResult : -ENOENT;
  }

  return scanResult;
}

// Searches rootpath and adds discovered ISOs to TargetList
static int _findISO(IsoDirectory *directory, TargetList *result, struct DeviceMapEntry *device,
                    const char *path, VcdCatalog *catalog) {
  // Read directory entries
  const char *name, *fileext;
  char titlePath[PATH_MAX + 1];
  int cwdLen = snprintf(titlePath, sizeof(titlePath), "%s", path);
  if (cwdLen <= 0 || (size_t)cwdLen >= sizeof(titlePath))
    return -ENAMETOOLONG;
  if (titlePath[cwdLen - 1] != '/') { // Add path separator if cwd doesn't have one
    if ((size_t)cwdLen >= sizeof(titlePath) - 1)
      return -ENAMETOOLONG;
    strcat(titlePath, "/");
    cwdLen++;
  }

  const int atRoot = curRecursionLevel == 1;
  curRecursionLevel++;

  int scanResult = 0;
  while (1) {
    int type;
    int status = readIsoDir(directory, &name, &type);
    if (status <= 0) {
      if (status < 0) scanResult = TITLE_SCAN_PARTIAL;
      break;
    }
    // Reset titlePath by ending string on base path
    titlePath[cwdLen] = '\0';
    if (strlen(name) > sizeof(titlePath)-1-(size_t)cwdLen) {
      scanResult = TITLE_SCAN_PARTIAL;
      continue;
    }

    // Ignore .files and directories
    if (name[0] == '.' ||
        (atRoot && !strcasecmp(name, BASE_CONFIG_PATH + 1)))
      continue;

    // Some network/removable drivers do not provide d_type.
    if (type == DT_UNKNOWN) {
      struct stat info;
      snprintf(titlePath + cwdLen, sizeof(titlePath) - cwdLen, "%s", name);
      if (stat(titlePath, &info) < 0) { scanResult = TITLE_SCAN_PARTIAL; continue; }
      type = S_ISDIR(info.st_mode) ? DT_DIR : DT_REG;
      titlePath[cwdLen] = '\0';
    }
    switch (type) {
    case DT_DIR:
      // Ignore directories if max scan depth is reached
      if (curRecursionLevel == MAX_SCAN_DEPTH)
        continue;

      // Ignore special and invalid directories (non-ASCII paths seem to return '?' and cause crashes when used with opendir)
      if ((name[0] == '$') || (name[0] == '?'))
        continue;

      for (int i = 0; i < sizeof(ignoredDirs) / sizeof(char *); i++) {
        if (!strcmp(ignoredDirs[i], name))
          goto next;
      }

      // Recurse using full paths, independently of the launcher's working directory.
      strcat(titlePath, name);
      IsoDirectory d;
      if (openIsoDir(&d, titlePath, catalog)) {
        scanResult = TITLE_SCAN_PARTIAL;
        continue;
      }
      // Process inner directory recursively
      int childResult = _findISO(&d, result, device, titlePath, catalog);
      if (closeIsoDir(&d) < 0 && childResult >= 0)
        childResult = TITLE_SCAN_PARTIAL;
      if (childResult == -ENOMEM) {
        scanResult = childResult;
        goto done;
      }
      if (childResult) scanResult = TITLE_SCAN_PARTIAL;

    next:
      break;
    default:
      fileext = strrchr(name, '.');
      int isPs1Image = 0;
      int isPlaylist = 0;
#ifdef LUNA_ENABLE_PSXCORE
      int isVcd = catalog && np_vcd_filename(name);
      isPs1Image = isVcd || (catalog && np_cue_filename(name));
      isPlaylist = catalog && lunaPsxPlaylistFilename(name);
      // PS2 titles on APA are HDL partitions, never metadata-volume ISOs.
      if (device->mode == MODE_HDL && !isPs1Image && !isPlaylist) continue;
#endif
      if (isPs1Image || isPlaylist || (fileext && !strcasecmp(fileext, ".iso"))) {
        // Generate full path
        strcat(titlePath, name);

        // Initialize target
        Target *title = calloc(sizeof(Target), 1);
        if (!title) { scanResult = -ENOMEM; goto done; }
        title->prev = NULL;
        title->next = NULL;
        title->fullPath = strdup(titlePath);
        title->device = device;
        title->platform = isPs1Image || isPlaylist ? TARGET_PS1 : TARGET_PS2;
        if (isPlaylist) title->discs = calloc(1, sizeof(*title->discs));

        // Get file name without the extension
        int nameLength = (int)(fileext - name);
        title->name = calloc(sizeof(char), nameLength + 1);
        if (!title->fullPath || !title->name || (isPlaylist && !title->discs)) {
          free(title->fullPath); free(title->name); free(title->discs); free(title);
          scanResult = -ENOMEM; goto done;
        }
        strncpy(title->name, name, nameLength);

        appendTarget(result, title);
#ifdef LUNA_ENABLE_PSXCORE
        if (isVcd && !catalog->disabled) rememberVcd(catalog, title, vcdStamp(directory, titlePath));
#endif
      }
    }
  }
done:
  curRecursionLevel--;

  return scanResult;
}

// Fills in title ID for every entry in the list
int processTitleID(TargetList *result, struct DeviceMapEntry *device, int completeScan) {
  if (result->total == 0)
    return 0;

  // PS1 images and playlists do not use the ISO title cache.
  TitleIDCache *cache = NULL;
  int ps2Count = 0;
  for (Target *t = result->first; t; t = t->next)
    if (t->device == device && t->platform == TARGET_PS2) ++ps2Count;
  if (ps2Count) {
    cache = malloc(sizeof(*cache));
    if (!cache) return -ENOMEM;
    int cacheResult = loadTitleIDCache(cache, device);
    if (cacheResult) {
      free(cache);
      if (cacheResult == -ENOMEM) return cacheResult;
      cache = NULL;
    }
  }
  // For every entry in target list, try to get title ID from cache
  // If cache doesn't have title ID for the path,
  // get it from ISO
  int cacheHits = 0, newIds = 0, scanResult = 0;
  Target *curTarget = result->first;
  while (curTarget != NULL) {
    // Ignore targets not belonging to the current device
    if (curTarget->device != device) {
      curTarget = curTarget->next;
      continue;
    }
#ifdef LUNA_ENABLE_PSXCORE
    if (curTarget->platform == TARGET_PS1) {
      if (curTarget->discs || curTarget->id) { curTarget=curTarget->next; continue; }
      char id[12];
      const char *error = lunaPsxDiscInfo(curTarget->fullPath,id);
      if (error && !strcmp(error, "disc-memory")) { freeTitleCache(cache); return -ENOMEM; }
      if (error && (!strcmp(error, "disc-open") || !strcmp(error, "disc-read"))) {
        scanResult = TITLE_SCAN_PARTIAL;
      }
      if (error) {
        curTarget=freeTarget(result,curTarget); continue;
      }
      curTarget->id = strdup(id);
      if (!curTarget->id) { freeTitleCache(cache); return -ENOMEM; }
      curTarget=curTarget->next; continue;
    }
#endif

    // Try to get title ID from cache
    char *titleID = cache ? getCachedTitleID(curTarget->fullPath, cache) : NULL;

    if (titleID != NULL) {
      cacheHits++;
      curTarget->id = strdup(titleID);
      if (!curTarget->id) { freeTitleCache(cache); return -ENOMEM; }
    } else { // Get title ID from ISO
      curTarget->id = getTitleID(curTarget->fullPath);
      if (curTarget->id == NULL) {
        // A bad image must not hide other readable games on the device.
        int error = errno;
        if (error == ENOMEM) {
          freeTitleCache(cache);
          return -ENOMEM;
        }
        if (error != EINVAL) scanResult = TITLE_SCAN_PARTIAL;
        curTarget = freeTarget(result, curTarget);
        continue;
      }
      newIds++;
    }

    curTarget = curTarget->next;
  }
  // An invalid ISO must be retried, but contributes no cache entry. Only
  // successful discoveries or removed entries change a complete cache.
  int changed = newIds || (cache && cacheHits != cache->total);
  freeTitleCache(cache);
  if (completeScan && !scanResult && changed) {
    (void)storeTitleIDCache(result, device);
  }
  return scanResult;
}

//
// Title cache
//

#define CACHE_MAGIC "NIDC"
#define CACHE_VERSION 2

const char titleIDCacheFile[] = "/cache.bin";
static const char titleIDCacheTempFile[] = "/cache.bin.tmp";

// Structs used to read and write cache file contents
typedef struct {
  char titleID[12];
  size_t pathLength; // Includes null-terminator
} CacheEntryHeader;

typedef struct {
  char magic[4];   // Must be always equal to CACHE_MAGIC
  uint8_t version; // Cache version
  int total;       // Total number of elements in cache file
} CacheMetadata;

// Saves TargetList into title ID cache on given storage device
int storeTitleIDCache(TargetList *list, struct DeviceMapEntry *device) {
  if (list->total == 0) {
    return 0;
  }

  // Get total number of valid cache entries
  int total = 0;
  Target *curTitle = list->first;
  while (curTitle != NULL) {
    if (curTitle->device == device && curTitle->platform == TARGET_PS2 &&
        curTitle->id && strlen(curTitle->id) == 11) {
      total++;
    }
    curTitle = curTitle->next;
  }
  if (total == 0) {
    return 0;
  }

  // Make sure path exists
  if (device->mode == MODE_NONE || device->mountpoint == NULL)
    return -ENODEV;

  // Prepare paths and header
  char cachePath[PATH_MAX];
  char tempPath[PATH_MAX];
  char dirPath[PATH_MAX];
  CacheEntryHeader header = {0};
  CacheMetadata meta = {.magic = CACHE_MAGIC, .version = CACHE_VERSION, .total = total};

  if (buildConfigFilePath(dirPath, sizeof(dirPath), device->mountpoint, NULL) ||
      buildConfigFilePath(cachePath, sizeof(cachePath), device->mountpoint, titleIDCacheFile) ||
      buildConfigFilePath(tempPath, sizeof(tempPath), device->mountpoint, titleIDCacheTempFile))
    return -ENAMETOOLONG;

  // Get path to config directory and make sure it exists
  struct stat st;
  if (stat(dirPath, &st) == -1) {
    if (mkdir(dirPath, 0777)) {
      return -EIO;
    }
  }

  // Open cache file for writing
  FILE *file = fopen(tempPath, "wb");
  if (file == NULL) {
    return -EIO;
  }

  int result;
  // Write cache file header
  result = fwrite(&meta, sizeof(CacheMetadata), 1, file);
  if (!result) {
    fclose(file);
    remove(tempPath);
    return -EIO;
  }

  // Write each entry
  curTitle = list->first;
  int mountpointLen = -1;
  while (curTitle != NULL) {
    // Ignore empty entries or entries not belonging to the current device
    if (!curTitle->id || (strlen(curTitle->id) < 11) || (curTitle->device != device) ||
        curTitle->platform != TARGET_PS2) {
      curTitle = curTitle->next;
      continue;
    }

    // Compare paths without the mountpoint
    mountpointLen = getRelativePathIdx(curTitle->fullPath);
    if (mountpointLen == -1) {
      curTitle = curTitle->next;
      continue;
    }

    // Write entry header
    memcpy(header.titleID, curTitle->id, sizeof(header.titleID));
    header.titleID[11] = '\0';
    header.pathLength = strlen(curTitle->fullPath) - mountpointLen + 1;
    result = fwrite(&header, sizeof(CacheEntryHeader), 1, file);
    if (!result) {
      fclose(file);
      remove(tempPath);
      return -EIO;
    }
    // Write full ISO path without the mountpoint
    result = fwrite(curTitle->fullPath + mountpointLen, header.pathLength, 1, file);
    if (!result) {
      fclose(file);
      remove(tempPath);
      return -EIO;
    }
    curTitle = curTitle->next;
  }
  int failed = fflush(file) != 0;
  if (fclose(file)) failed = 1;
  if (failed) {
    remove(tempPath);
    return -EIO;
  }

  remove(cachePath);
  if (rename(tempPath, cachePath)) {
    return -EIO;
  }

  return 0;
}

static int compareCachePaths(const void *left, const void *right) {
  const CacheEntry *a = left, *b = right;
  return strcmp(a->fullPath, b->fullPath);
}

int loadTitleIDCache(TitleIDCache *cache, struct DeviceMapEntry *device) {
  cache->total = 0;
  cache->next = 0;
  cache->entries = NULL;
  // Make sure path exists
  if (device->mode == MODE_NONE || device->mountpoint == NULL)
    return -ENODEV;

  // Open cache file for reading
  char cachePath[PATH_MAX];
  if (buildConfigFilePath(cachePath, sizeof(cachePath), device->mountpoint, titleIDCacheFile))
    return -ENAMETOOLONG;

  FILE *file = fopen(cachePath, "rb");
  if (file == NULL) {
    if (!buildConfigFilePath(cachePath, sizeof(cachePath), device->mountpoint,
                             titleIDCacheTempFile))
      file = fopen(cachePath, "rb");
  }
  if (file == NULL)
    return -ENOENT;

  int result = -EINVAL;
  int readIndex = 0;
  CacheEntry *entries = NULL;

  // Read cache file header
  CacheMetadata meta;
  if (fread(&meta, sizeof(CacheMetadata), 1, file) != 1) {
    result = -EIO;
    goto fail;
  }

  // Make sure header is valid
  if (memcmp(meta.magic, CACHE_MAGIC, sizeof(meta.magic)) != 0) {
    goto fail;
  }
  if (meta.version != CACHE_VERSION) {
    goto fail;
  }

  long entriesStart = ftell(file);
  if (meta.total < 0 || fseek(file, 0, SEEK_END) != 0) {
    goto fail;
  }
  long fileSize = ftell(file);
  if (entriesStart < 0 || fileSize < entriesStart ||
      meta.total > (fileSize - entriesStart) / (long)(sizeof(CacheEntryHeader) + 2) ||
      (size_t)meta.total > SIZE_MAX / sizeof(CacheEntry) ||
      fseek(file, entriesStart, SEEK_SET) != 0) {
    goto fail;
  }

  // Allocate memory for cache entries based on total entry count from header metadata
  if (meta.total > 0)
    entries = malloc(sizeof(CacheEntry) * (size_t)meta.total);
  if (meta.total > 0 && entries == NULL) {
    result = -ENOMEM;
    goto fail;
  }

  // Read each entry into cache
  CacheEntryHeader header;
  char pathBuf[PATH_MAX + 1];
  while (readIndex < meta.total) {
    // Read cache entry header
    pathBuf[0] = '\0';
    if (fread(&header, sizeof(CacheEntryHeader), 1, file) != 1) {
      result = -EIO;
      goto fail;
    }
    if (header.pathLength < 2 || header.pathLength > PATH_MAX ||
        header.titleID[11] != '\0' || memchr(header.titleID, '\0', 11)) {
      goto fail;
    }
    // Read ISO path
    if (fread(pathBuf, header.pathLength, 1, file) != 1) {
      result = -EIO;
      goto fail;
    }
    if (pathBuf[header.pathLength - 1] != '\0' ||
        memchr(pathBuf, '\0', header.pathLength - 1)) {
      goto fail;
    }

    // Store entry in cache
    CacheEntry entry;
    memcpy(entry.titleID, header.titleID, sizeof(entry.titleID));
    entry.titleID[11] = '\0';
    entry.fullPath = strdup(pathBuf);
    if (!entry.fullPath) {
      result = -ENOMEM;
      goto fail;
    }
    entries[readIndex] = entry;
    readIndex++;
  }
  if (fclose(file)) {
    file = NULL;
    result = -EIO;
    goto fail;
  }

  cache->entries = entries;
  cache->total = readIndex;
  return 0;
fail:
  if (file)
    fclose(file);
  for (int i = 0; i < readIndex; i++)
    free(entries[i].fullPath);
  free(entries);
  return result;
}

// Returns a pointer to title ID or NULL if fullPath is not found in the cache
char *getCachedTitleID(char *fullPath, TitleIDCache *cache) {
  int mountpointLen = getRelativePathIdx(fullPath);
  if (mountpointLen == -1) {
    return NULL;
  }

  // New caches are written in discovery order. On unchanged drives this is
  // one comparison per ISO. Fall back once for older or reordered libraries.
  const char *path = fullPath + mountpointLen;
  if (cache->next >= 0) {
    if (cache->next < cache->total && !strcmp(cache->entries[cache->next].fullPath, path))
      return cache->entries[cache->next++].titleID;
    if (cache->total > 1)
      qsort(cache->entries, (size_t)cache->total, sizeof(*cache->entries), compareCachePaths);
    cache->next = -1;
  }
  int low = 0, high = cache->total;
  while (low < high) {
    int middle = low + (high - low) / 2;
    int difference = strcmp(cache->entries[middle].fullPath, path);
    if (!difference) return cache->entries[middle].titleID;
    if (difference < 0) low = middle + 1;
    else high = middle;
  }
  return NULL;
}

// Frees memory used by title ID cache
// All pointers to cache entries (including title IDs) will be invalid
void freeTitleCache(TitleIDCache *cache) {
  if (cache == NULL)
    return;

  for (int i = 0; i < cache->total; i++) {
    free(cache->entries[i].fullPath);
  }

  free(cache->entries);
  free(cache);
}
