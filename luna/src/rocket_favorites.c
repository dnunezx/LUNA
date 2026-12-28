#include "rocket_favorites.h"
#include "devices/devices.h"
#include "rocket_cover_cache.h"
#include "rocket_quick_play.h"
#include "ui/worker_lifecycle.h"
#include <kernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define FAVORITE_LEGACY_COUNT 6
#define FAVORITE_MAX 2048
// Match ROCKET's 8 MiB staging region for 128 x 160 RGBA covers.
#define FAVORITE_COVER_LIMIT ((8u * 1024u * 1024u) / ROCKET_COVER_CACHE_BYTES)
#define FAVORITE_MAGIC 0x56414652u /* RFAV */
#define FAVORITE_VERSION_METADATA 2
#define FAVORITE_VERSION 3
#define FAVORITE_JOB_INTERVAL_MS 200
#define FAVORITE_RECHECK_INTERVAL_MS 60000
#define FAVORITE_VERIFY_INTERVAL_MS 600000
#define FAVORITE_RETRY_INTERVAL_MS 5000

typedef struct {
  char titleId[16];
  char title[96];
  char path[256];
  uint32_t hasCover;
  uint32_t coverHash;
} RocketFavorite;

typedef struct {
  uint32_t magic;
  uint16_t version;
  uint16_t count;
  uint32_t entriesHash;
  RocketFavorite entries[];
} RocketFavoriteFile;

typedef struct {
  char volume[PATH_MAX + 1];
  char sourcePath[PATH_MAX + 1];
  char titleId[16];
} RocketCoverJob;

// Cover sweeps outlive the verified metadata snapshot. Keep their inputs
// independent so neither the worker nor the sweep needs to borrow targets.
typedef struct {
  char *path;
  char titleId[16];
} FavoriteCoverSource;

_Static_assert(offsetof(RocketFavoriteFile, entries) == 12, "ROCKET favorites header size");
_Static_assert(sizeof(RocketFavorite) == 376, "ROCKET favorite entry size");

static char metadataPath[] = "mc0:/APP_LUNA/FAVORITE.DAT";
static char backupPath[] = "mc0:/APP_LUNA/FAVORITE.BAK";
static int metadataEnabled;
static RocketFavoriteFile *pendingMetadata, *activeMetadata;
static FavoriteCoverSource *pendingSources;
static unsigned sourceCount;
static RocketCoverJob activeCover;
static unsigned cursor, readyCovers, revision, activeRevision;
static uint8_t verified[FAVORITE_MAX];
static uint32_t nextServiceMs, nextVerifyMs, retryMs;
static int deadlineSet, metadataJob, flushOnStop, retryPending;

static uint8_t workerStack[0x5000] __attribute__((aligned(16)));
static int workerId = -1, wakeSema = -1, doneSema = -1;
enum { JOB_IDLE, JOB_RUNNING, JOB_DONE, JOB_RETRY, JOB_FAILED };
static volatile int jobState, coverReady, cancelled, stopping;

static void resetSweep(void) {
  cursor = 0;
  readyCovers = 0;
}

static unsigned favoriteCoverIndex(unsigned position, unsigned count) {
  // Same as ROCKET: stage 0, 1, 2, then the last two (wrap-left), then 3 onward.
  if (count <= FAVORITE_LEGACY_COUNT || position < 3)
    return position;
  if (position < 5)
    return count - (position - 2);
  return position - 2;
}

void rocketFavoritesConfigure(const char *directory) {
  metadataEnabled = directory && !strncasecmp(directory, "mc", 2) &&
      (directory[2] == '0' || directory[2] == '1') &&
      (!strcasecmp(directory + 3, ":/APP_LUNA/") || !strcasecmp(directory + 3, ":/APP_LUNA"));
  if (metadataEnabled)
    metadataPath[2] = backupPath[2] = directory[2];
}

static size_t metadataBytes(const RocketFavoriteFile *file) {
  return offsetof(RocketFavoriteFile, entries) + file->count * sizeof(file->entries[0]);
}

static int readMetadata(const char *path, const RocketFavoriteFile *expected, int *equal,
                        unsigned selected, RocketFavorite *selectedEntry,
                        const volatile int *stop) {
  if (selectedEntry) selectedEntry->titleId[0] = '\0';
  FILE *file = fopen(path, "rb");
  if (!file) return 0;
  RocketFavoriteFile header;
  int valid = fread(&header, sizeof(header), 1, file) == 1 && header.magic == FAVORITE_MAGIC &&
      ((header.version == FAVORITE_VERSION && header.count <= FAVORITE_MAX) ||
       ((header.version == 1 || header.version == FAVORITE_VERSION_METADATA) &&
        header.count <= FAVORITE_LEGACY_COUNT));
  int same = valid && expected && !memcmp(&header, expected, sizeof(header));
  uint32_t hash = 2166136261u;
  for (unsigned i = 0; valid && i < header.count; i++) {
    if (stop && *stop) {
      valid = 0;
      break;
    }
    RocketFavorite entry;
    valid = fread(&entry, sizeof(entry), 1, file) == 1 &&
        entry.titleId[0] && !entry.titleId[sizeof(entry.titleId) - 1] &&
        entry.title[0] && !entry.title[sizeof(entry.title) - 1] &&
        entry.path[0] && !entry.path[sizeof(entry.path) - 1] && entry.hasCover <= 1 &&
        (header.version == 1 || (!entry.hasCover && !entry.coverHash));
    if (!valid) break;
    const uint8_t *bytes = (const uint8_t *)&entry;
    for (size_t offset = 0; offset < sizeof(entry); offset++)
      hash = (hash ^ bytes[offset]) * 16777619u;
    if (same && memcmp(&entry, &expected->entries[i], sizeof(entry))) same = 0;
    if (selectedEntry && i == selected) *selectedEntry = entry;
  }
  valid = valid && hash == header.entriesHash;
  if (valid && header.version != 1)
    valid = !fseek(file, 0, SEEK_END) && ftell(file) == (long)metadataBytes(&header);
  if (equal) *equal = valid && same;
  return !fclose(file) && valid;
}

static int writeVerifiedMetadata(const char *path, const RocketFavoriteFile *data) {
  if (cancelled) return -1;
  int equal = 0;
  size_t bytes = metadataBytes(data);
  FILE *file = fopen(path, "wb");
  if (!file) return -1;
  size_t offset = 0;
  const unsigned char *record = (const unsigned char *)data;
  while (offset < bytes && !cancelled) {
    size_t chunk = bytes - offset < 8192 ? bytes - offset : 8192;
    if (fwrite(record + offset, 1, chunk, file) != chunk) break;
    offset += chunk;
  }
  if (fclose(file) || offset != bytes || cancelled) return -1;
  return readMetadata(path, data, &equal, 0, NULL, &cancelled) && equal ? 0 : -1;
}

static int writeMetadata(const RocketFavoriteFile *data) {
  // ROM memory-card drivers can reject both rename and mcRename. Both
  // readers already fall back to .BAK. Keep one verified file intact at
  // every step, including when recovering from an interrupted primary write.
  if (cancelled) return -1;
  int equal = 0;
  int primaryValid = readMetadata(metadataPath, data, &equal, 0, NULL, &cancelled);
  if (primaryValid && equal) return 0;
  if (cancelled) return -1;
  int backupValid = readMetadata(backupPath, data, &equal, 0, NULL, &cancelled);
  if (!backupValid || (primaryValid && !equal)) {
    if (writeVerifiedMetadata(backupPath, data)) return -1;
  }
  return writeVerifiedMetadata(metadataPath, data);
}

Target *rocketFindFavorite(TargetList *titles, const char *selection) {
  if (!metadataEnabled || !titles || !selection) return NULL;
  size_t digits = strspn(selection, "0123456789");
  if (!digits || digits > 4 || selection[digits] != ',' || strlen(selection + digits + 1) != 8 ||
      strspn(selection + digits + 1, "0123456789ABCDEFabcdef") != 8) return NULL;
  unsigned index = strtoul(selection, NULL, 10);
  if (index >= FAVORITE_MAX) return NULL;
  RocketFavorite entry;
  if (!readMetadata(metadataPath, NULL, NULL, index, &entry, NULL) &&
      !readMetadata(backupPath, NULL, NULL, index, &entry, NULL)) return NULL;
  if (!entry.titleId[0] ||
      rocketQuickPlayHash(&entry, sizeof(entry)) != strtoul(selection + digits + 1, NULL, 16)) return NULL;
  Target *matching = NULL;
  for (Target *target = titles->first; target; target = target->next) {
    if (target->id && target->fullPath && !strcmp(target->id, entry.titleId) &&
        !strcmp(target->fullPath, entry.path)) {
      if (matching) return NULL;
      matching = target;
    }
  }
  return matching;
}

int rocketFavoritesQueue(const TargetList *favorites, int edited) {
  unsigned capacity = favorites->total < FAVORITE_MAX ? favorites->total : FAVORITE_MAX;
  rocketFavoritesPause();
  // An active cover job already owns its path and ID. An active metadata
  // job still borrows its snapshot until finishJob observes completion.
  for (unsigned i = 0; i < sourceCount; i++) free(pendingSources[i].path);
  if (pendingMetadata != activeMetadata) free(pendingMetadata);
  free(pendingSources);
  sourceCount = 0;
  revision++;
  RocketFavoriteFile *data = metadataEnabled ?
      calloc(1, sizeof(*data) + capacity * sizeof(data->entries[0])) : NULL;
  FavoriteCoverSource *sources = capacity ? calloc(capacity, sizeof(*sources)) : NULL;
  if ((metadataEnabled && !data) || (capacity && !sources)) {
    free(data);
    free(sources);
    // Never publish a superseded snapshot on a later handoff.
    pendingMetadata = NULL;
    pendingSources = NULL;
    flushOnStop = 0;
    return -1;
  }
  pendingMetadata = data;
  pendingSources = sources;
  for (int i = 0; i < favorites->total && sourceCount < capacity; i++) {
    const Target *target = favorites->byIndex[i];
    RocketFavorite *entry = data ? &data->entries[sourceCount] : NULL;
    if (!target->id || !target->id[0] || strlen(target->id) >= sizeof(sources->titleId) ||
        !target->fullPath || !target->fullPath[0] || strlen(target->fullPath) >= sizeof(entry->path) ||
        !target->device) continue;
    if (entry) {
      strcpy(entry->titleId, target->id);
      strcpy(entry->path, target->fullPath);
      snprintf(entry->title, sizeof(entry->title), "%s",
               target->name && target->name[0] ? target->name : target->id);
    }
    const struct DeviceMapEntry *device = target->device->metadev ? target->device->metadev : target->device;
    char source[PATH_MAX + 1];
    strcpy(sources[sourceCount].titleId, target->id);
    if (!buildCoverArtPath(source, sizeof(source), device, target->id))
      sources[sourceCount].path = strdup(source);
    sourceCount++;
  }
  if (data) {
    data->magic = FAVORITE_MAGIC;
    data->count = sourceCount;
    data->version = data->count <= FAVORITE_LEGACY_COUNT ? FAVORITE_VERSION_METADATA : FAVORITE_VERSION;
    data->entriesHash = rocketQuickPlayHash(data->entries, data->count * sizeof(data->entries[0]));
  }
  flushOnStop = metadataEnabled && (edited || flushOnStop);
  retryPending = 0;
  resetSweep();
  deadlineSet = 0;
  return 0;
}

static void runJob(void) {
  coverReady = 0;
  if (metadataJob) {
    int result = writeMetadata(activeMetadata);
    jobState = !result ? JOB_DONE : cancelled ? JOB_RETRY : JOB_FAILED;
  } else {
    if (!cancelled && activeCover.volume[0])
      coverReady = rocketCacheCover(activeCover.volume, activeCover.sourcePath, activeCover.titleId, &cancelled);
    jobState = cancelled ? JOB_RETRY : JOB_DONE;
  }
}

static void favoritesWorker(void) {
  for (;;) {
    WaitSema(wakeSema);
    if (stopping) break;
    runJob();
  }
  SignalSema(doneSema);
  ExitThread();
}

static int startWorker(void) {
  extern void *_gp;
  ee_sema_t sema = {.init_count = 0, .max_count = 1};
  wakeSema = CreateSema(&sema);
  doneSema = CreateSema(&sema);
  if (wakeSema >= 0 && doneSema >= 0) {
    ee_thread_t thread = {.func = favoritesWorker, .stack = workerStack, .stack_size = sizeof(workerStack),
                          .gp_reg = &_gp, .initial_priority = 0x28};
    workerId = CreateThread(&thread);
    if (workerId >= 0 && StartThread(workerId, NULL) >= 0) return 0;
    if (workerId >= 0) DeleteThread(workerId);
    workerId = -1;
  }
  if (wakeSema >= 0) DeleteSema(wakeSema);
  if (doneSema >= 0) DeleteSema(doneSema);
  wakeSema = doneSema = -1;
  return -1;
}

static void metadataSynced(void) {
  free(pendingMetadata);
  pendingMetadata = NULL;
  flushOnStop = retryPending = 0;
}

// Only the foreground thread advances the snapshot. A cancelled job keeps
// its position, and completion for an older revision cannot clear a new edit.
static void finishJob(uint32_t now) {
  if (activeMetadata != pendingMetadata) free(activeMetadata);
  activeMetadata = NULL;
  if (activeRevision == revision) {
    if (jobState == JOB_DONE) {
      if (metadataJob)
        metadataSynced();
      else {
        verified[cursor++] = coverReady;
        readyCovers += coverReady;
      }
    } else if (jobState == JOB_FAILED) {
      retryPending = 1;
      retryMs = now + FAVORITE_RETRY_INTERVAL_MS;
    }
  }
  jobState = JOB_IDLE;
}

void rocketFavoritesService(uint32_t now) {
  if (jobState == JOB_RUNNING) return;
  if (jobState != JOB_IDLE) finishJob(now);
  if (!pendingMetadata && !sourceCount) return;
  metadataJob = pendingMetadata && (!retryPending || (int32_t)(now - retryMs) >= 0);
  if (!metadataJob && deadlineSet && (int32_t)(now - nextServiceMs) < 0) return;
  if (!deadlineSet || (int32_t)(now - nextVerifyMs) >= 0) {
    memset(verified, 0, sizeof(verified));
    nextVerifyMs = now + FAVORITE_VERIFY_INTERVAL_MS;
    deadlineSet = 1;
    resetSweep();
  }
  // Retry missing art every minute. Recheck good cache entries (including
  // their source PNGs) on a new snapshot or a much less frequent full sweep.
  while (cursor < sourceCount && readyCovers < FAVORITE_COVER_LIMIT && verified[cursor]) {
    cursor++;
    readyCovers++;
  }
  if (!metadataJob && (cursor >= sourceCount || readyCovers >= FAVORITE_COVER_LIMIT)) {
    resetSweep();
    nextServiceMs = now + FAVORITE_RECHECK_INTERVAL_MS;
    return;
  }
  if (workerId < 0 && startWorker()) {
    nextServiceMs = now + FAVORITE_RECHECK_INTERVAL_MS;
    retryPending = 1;
    retryMs = nextServiceMs;
    return;
  }
  nextServiceMs = now + FAVORITE_JOB_INTERVAL_MS;
  if (metadataJob)
    activeMetadata = pendingMetadata;
  else {
    unsigned index = favoriteCoverIndex(cursor, sourceCount);
    const char *source = pendingSources[index].path;
    activeCover.volume[0] = '\0';
    if (source) {
      // APA can put ART under pfs0:/OPL. Keep ROCKET at the volume root.
      size_t rootLength = strcspn(source, "/");
      memcpy(activeCover.volume, source, rootLength);
      activeCover.volume[rootLength] = '\0';
      strcpy(activeCover.sourcePath, source);
      strcpy(activeCover.titleId, pendingSources[index].titleId);
    }
  }
  activeRevision = revision;
  cancelled = 0;
  jobState = JOB_RUNNING;
  SignalSema(wakeSema);
}

void rocketFavoritesPause(void) {
  if (jobState == JOB_RUNNING) cancelled = 1;
}

void rocketFavoritesStop(void) {
  if (workerId >= 0) {
    stopping = cancelled = 1;
    SignalSema(wakeSema);
    WaitSema(doneSema);
    deleteFinishedWorker(workerId);
    workerId = -1;
    stopping = 0;
  }
  if (wakeSema >= 0) DeleteSema(wakeSema);
  if (doneSema >= 0) DeleteSema(doneSema);
  wakeSema = doneSema = -1;
  finishJob(0);
  // Stop and join the worker before touching the boot card from this thread.
  // Only an unsynced user edit can add I/O to launch. Artwork stays optional.
  if (flushOnStop && pendingMetadata) {
    cancelled = 0;
    if (!writeMetadata(pendingMetadata))
      metadataSynced();
  }
}
