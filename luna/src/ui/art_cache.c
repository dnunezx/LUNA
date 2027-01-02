#include "ui/animation.h"
// Original LUNA code: Danny Nunez (dnunezx) 2026
#include "devices/devices.h"
#include "ui/art_cache.h"
#include "ui/worker_lifecycle.h"
#include "ui/graphics.h"
#include "ui/navigation.h"
#include "ui/collection_art.h"
#include "ui/views.h"
#include "ui/ui.h"

#include <malloc.h>
#include <gsToolkit.h>
#include <kernel.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define COLLECTION_ART_FOREGROUND_PRIORITY 0x1f
#define COLLECTION_ART_BACKGROUND_PRIORITY 0x22
#define PSBBN_THUMBNAIL_SIZE 64
#define PSBBN_PREVIEW_SIZE 128
#define CASE_THUMBNAIL_WIDTH 64
#define CASE_THUMBNAIL_HEIGHT 96

typedef struct {
  uint8_t r, g, b, a;
} PSBBNPixel;

GSTEXTURE *coverTexture;
GSTEXTURE *classicPreviousCoverTexture;
GSTEXTURE *discTexture;
GSTEXTURE *psbbnCoverTextures[PSBBN_COVER_CACHE_COUNT];
uint8_t psbbnCoverLoaded[PSBBN_COVER_CACHE_COUNT];
static void *psbbnCoverSourcePixels[PSBBN_COVER_CACHE_COUNT];
static int psbbnCoverSourceWidth[PSBBN_COVER_CACHE_COUNT];
static int psbbnCoverSourceHeight[PSBBN_COVER_CACHE_COUNT];
static void *collectionCoverThumbnailPixels[PSBBN_COVER_CACHE_COUNT];
static void *collectionCoverPreviewPixels[PSBBN_COVER_CACHE_COUNT];
static uint8_t collectionCoverResidentLevel[PSBBN_COVER_CACHE_COUNT];
static char collectionCoverKeys[PSBBN_COVER_CACHE_COUNT][255];
static CollectionArtReuseCache collectionReuseCache;
static int collectionNavigationDirection;
static TargetList *collectionPrefetchTitles;
static int collectionPrefetchSelected = -1, collectionPrefetchTotal, collectionPrefetchDirection;
static uint32_t collectionPrefetchGeneration;
static char collectionDemandPaths[COLLECTION_DEMAND_COUNT][COLLECTION_ART_PATH];
// The 3D shelf holds one visible page and a separate full-size preview.
GSTEXTURE *gridCoverTextures[CASE_GRID_PAGE_SIZE];
uint8_t gridCoverLoaded[CASE_GRID_PAGE_SIZE];
static uint8_t gridCoverAttempted[CASE_GRID_PAGE_SIZE];
static uint8_t gridCoverResolved[CASE_GRID_PAGE_SIZE];
static uint32_t gridPageGeneration;
typedef struct {
  char path[255];
  PSBBNPixel *pixels;
  int width, height;
  uint32_t lastUsed;
  uint8_t state; // 0: empty, 1: thumbnail, 2: missing file
} GridThumbnailCacheEntry;
static GridThumbnailCacheEntry gridThumbnailCache[CASE_GRID_PAGE_SIZE];
static uint32_t gridThumbnailCacheClock;
GSTEXTURE *gridSelectedTexture;
uint8_t gridSelectedLoaded;
static uint32_t gridSelectedGeneration;
static uint8_t gridSelectedStatus; // 0: idle, 1: loading, 2: ready, 3: missing
static char gridSelectedPath[255];
static GSTEXTURE *orbsLogoTextures[ORBS_LOGO_CACHE_COUNT];
static uint8_t orbsLogoLoaded[ORBS_LOGO_CACHE_COUNT];
static uint8_t orbsLogoSlots[ORBS_LOGO_CACHE_COUNT];
static int orbsLogoTargets[ORBS_LOGO_CACHE_COUNT];
static uint8_t orbsLogoResolved[ORBS_LOGO_CACHE_COUNT];

static const char artPath[] = "/ART";
static const char psbbnArtPath[] = "/ART/PSBBN";

extern void *_gp;
static int classicArtThreadId = -1;
static int classicArtWakeSema = -1;
static int classicArtDoneSema = -1;
static volatile int classicArtStopping;
static uint8_t classicArtStack[16384] __attribute__((aligned(16)));
static volatile uint32_t classicArtGeneration;
static volatile int classicArtPending;
static char classicCoverPath[255];
static char classicDiscPath[255];
static struct {
  volatile int state; // 0: idle, 1: decoding, 2: ready
  uint32_t generation;
  char coverPath[255];
  char discPath[255];
  GSTEXTURE cover;
  GSTEXTURE disc;
  int coverResult;
  int discResult;
} classicArtJob;
static int collectionArtThreadId = -1;
static int collectionArtForeground;
static int genreCoverArt;
static int collectionArtWakeSema = -1;
static int collectionArtDoneSema = -1;
static volatile int collectionArtStopping;
static uint8_t collectionArtStack[16384] __attribute__((aligned(16)));
static uint32_t collectionArtGeneration;
static uint8_t collectionCoverAttempted[PSBBN_COVER_CACHE_COUNT];
// Both nonzero states are ready for display. Keep the missing-art fallback
// visible during a retry, including across slot rotations and view handoffs.
enum { COVER_RESOLVED = 1, COVER_MISSING_RETRYABLE = 2 };
static uint8_t collectionCoverResolved[PSBBN_COVER_CACHE_COUNT];
static uint32_t missingFocusSince;
typedef struct {
  volatile int state; // 0: idle, 1: decoding, 2: ready
  volatile int cancelled;
  uint32_t generation;
  char path[255];
  GSTEXTURE texture;
  void *sourcePixels;
  void *previewPixels;
  int sourceWidth;
  int sourceHeight;
  int result;
  int prefetch;
  int retry;
  int genreCover;
} PSBBNArtJob;
static PSBBNArtJob collectionArtJob;
static int collectionFarArtThreadId = -1;
static int collectionFarArtWakeSema = -1;
static int collectionFarArtDoneSema = -1;
static volatile int collectionFarArtStopping;
static int collectionFarArtStartAttempted;
static uint8_t collectionFarArtStack[16384] __attribute__((aligned(16)));
static PSBBNArtJob collectionFarArtJob;
static int orbitArtThreadId = -1;
static int orbitArtWakeSema = -1;
static int orbitArtDoneSema = -1;
static volatile int orbitArtStopping;
static uint8_t orbitArtStack[16384] __attribute__((aligned(16)));
static uint32_t orbitArtGeneration;
static PSBBNArtJob orbitArtJob;
#define ORBIT_COVER_FADE_MS 140U
#define ORBIT_COVER_HOLD_MS 250U
typedef struct {
  GSTEXTURE *owner;
  GSTEXTURE outgoing;
  uint32_t capturedMs, readyMs;
  int ready;
} OrbitCoverHandoff;
static OrbitCoverHandoff orbitCoverHandoffs[PSBBN_COVER_CACHE_COUNT];

static void releaseOrbitOutgoing(OrbitCoverHandoff *handoff) {
  if (handoff->outgoing.Vram != 0)
    gsKit_TexManager_free(gsGlobal, &handoff->outgoing);
  free(handoff->outgoing.Mem);
  memset(&handoff->outgoing, 0, sizeof(handoff->outgoing));
}

static void clearOrbitCoverHandoffs(void) {
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    releaseOrbitOutgoing(&orbitCoverHandoffs[i]);
    memset(&orbitCoverHandoffs[i], 0, sizeof(orbitCoverHandoffs[i]));
  }
}

static void captureOrbitOutgoing(int cacheIdx) {
  GSTEXTURE *owner = psbbnCoverTextures[cacheIdx];
  OrbitCoverHandoff *handoff = NULL;
  // Track the texture object, which moves between slots during navigation.
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    if (orbitCoverHandoffs[i].owner == owner) {
      handoff = &orbitCoverHandoffs[i];
      break;
    }
    if (handoff == NULL && orbitCoverHandoffs[i].owner == NULL)
      handoff = &orbitCoverHandoffs[i];
  }
  if (handoff == NULL)
    return;
  releaseOrbitOutgoing(handoff);
  memset(handoff, 0, sizeof(*handoff));
  handoff->owner = owner;
  handoff->capturedMs = uiNowMs();
  if (!psbbnCoverLoaded[cacheIdx] || collectionCoverThumbnailPixels[cacheIdx] == NULL)
    return;
  // A rear cover needs only its 64px thumbnail, independent of the reused slot.
  size_t bytes = gsKit_texture_size(PSBBN_THUMBNAIL_SIZE, PSBBN_THUMBNAIL_SIZE, GS_PSM_CT32);
  handoff->outgoing.Mem = memalign(128, bytes);
  if (handoff->outgoing.Mem == NULL)
    return;
  memcpy(handoff->outgoing.Mem, collectionCoverThumbnailPixels[cacheIdx], bytes);
  handoff->outgoing.Width = handoff->outgoing.Height = PSBBN_THUMBNAIL_SIZE;
  handoff->outgoing.PSM = GS_PSM_CT32;
  handoff->outgoing.Filter = GS_FILTER_LINEAR;
  handoff->outgoing.Delayed = 1;
}

GSTEXTURE *orbitCoverHandoff(int cacheIdx, uint32_t now, int *outgoingVisibility,
                           int *incomingVisibility) {
  *outgoingVisibility = 0;
  *incomingVisibility = 1000;
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    OrbitCoverHandoff *handoff = &orbitCoverHandoffs[i];
    if (handoff->owner == NULL || handoff->owner != psbbnCoverTextures[cacheIdx])
      continue;
    if (!handoff->ready && (psbbnCoverLoaded[cacheIdx] || collectionCoverResolved[cacheIdx])) {
      handoff->ready = 1;
      handoff->readyMs = now;
    }
    uint32_t elapsed = handoff->ready ? lunaAnimationElapsed(LUNA_ANIM_ARTWORK,now - handoff->readyMs) : 0;
    int progress = elapsed >= ORBIT_COVER_FADE_MS ? 1000 :
        (int)(elapsed * 1000U / ORBIT_COVER_FADE_MS);
    *incomingVisibility = handoff->ready ? progress : 0;
    uint32_t age = lunaAnimationElapsed(LUNA_ANIM_ARTWORK,now - handoff->capturedMs);
    int remaining = age <= ORBIT_COVER_HOLD_MS ? 1000 :
        age >= ORBIT_COVER_HOLD_MS + ORBIT_COVER_FADE_MS ? 0 :
        1000 - (int)((age - ORBIT_COVER_HOLD_MS) * 1000U / ORBIT_COVER_FADE_MS);
    *outgoingVisibility = remaining < 1000 - progress ? remaining : 1000 - progress;
    if (*outgoingVisibility == 0)
      releaseOrbitOutgoing(handoff);
    if (handoff->ready && progress == 1000) {
      memset(handoff, 0, sizeof(*handoff));
      return NULL;
    }
    return handoff->outgoing.Mem != NULL ? &handoff->outgoing : NULL;
  }
  return NULL;
}
static int gridArtThreadId = -1;
static int gridArtWakeSema = -1;
static int gridArtDoneSema = -1;
static volatile int gridArtStopping;
static int gridArtAccepting;
static uint8_t gridArtStack[16384] __attribute__((aligned(16)));
static struct {
  volatile int state; // 0: idle, 1: decoding, 2: ready
  int slot; // -1 for the full-size preview, otherwise a shelf thumbnail
  uint32_t generation;
  char path[255];
  GSTEXTURE texture;
  int result;
  int missingFile;
} gridArtJob;
static int scrollArtThreadId = -1;
static int scrollArtWakeSema = -1;
static int scrollArtDoneSema = -1;
static volatile int scrollArtStopping;
static uint8_t scrollArtStack[16384] __attribute__((aligned(16)));
static volatile uint32_t scrollArtGeneration;
static GSTEXTURE scrollCoverTexture;
static char scrollCoverPath[255];
static char scrollCoverLoadedPath[255];
static uint32_t scrollCoverDueMs;
static int scrollCoverResolved;
static int scrollCoverFast;
static struct {
  GSTEXTURE texture;
  char path[255];
  int resolved;
} scrollCarouselCovers[ORBS_LOGO_CACHE_COUNT];
static int scrollCarouselSlots[ORBS_LOGO_CACHE_COUNT];
enum { SCROLL_JOB_LOGO, SCROLL_JOB_COVER, SCROLL_JOB_CAROUSEL };
static struct {
  volatile int state; // 0: idle, 1: decoding, 2: ready
  int kind;
  int targetIdx;
  uint32_t generation;
  char path[255];
  GSTEXTURE texture;
  int result;
} scrollArtJob;

static void classicArtWorker(void);
static void stopClassicArtWorker(void);
static void collectionArtWorker(void);
static void stopCollectionArtWorker(void);
static void collectionFarArtWorker(void);
static int collectionCoverPath(TargetList *titles, int selectedTitleIdx, int cacheIdx,
                               char *path, size_t capacity);
static void orbitArtWorker(void);
static void stopOrbitArtWorker(void);
static void gridArtWorker(void);
static void startGridArtWorker(void);
static void stopGridArtWorker(void);
static void scrollArtWorker(void);
static void stopScrollArtWorker(void);

static void clearGridThumbnails(void) {
  for (int i = 0; i < CASE_GRID_PAGE_SIZE; i++)
    free(gridThumbnailCache[i].pixels);
  memset(gridThumbnailCache, 0, sizeof(gridThumbnailCache));
  gridThumbnailCacheClock = 0;
}

static char artPathBuffer[255];

int artCacheInit(void) {
  coverTexture = calloc(sizeof(GSTEXTURE), 1);
  classicPreviousCoverTexture = calloc(sizeof(GSTEXTURE), 1);
  discTexture = calloc(sizeof(GSTEXTURE), 1);
  if (coverTexture == NULL || classicPreviousCoverTexture == NULL || discTexture == NULL) {
    artCacheShutdown();
    return -1;
  }
  coverTexture->Delayed = 1;
  classicPreviousCoverTexture->Delayed = 1;
  discTexture->Delayed = 1;

  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    psbbnCoverTextures[i] = calloc(sizeof(GSTEXTURE), 1);
    if (psbbnCoverTextures[i] == NULL) {
      artCacheShutdown();
      return -1;
    }
    psbbnCoverTextures[i]->Delayed = 1;
  }
  for (int i = 0; i < CASE_GRID_PAGE_SIZE; i++) {
    gridCoverTextures[i] = calloc(sizeof(GSTEXTURE), 1);
    if (gridCoverTextures[i] == NULL) {
      artCacheShutdown();
      return -1;
    }
    gridCoverTextures[i]->Delayed = 1;
  }
  gridSelectedTexture = calloc(sizeof(GSTEXTURE), 1);
  if (gridSelectedTexture == NULL) {
    artCacheShutdown();
    return -1;
  }
  gridSelectedTexture->Delayed = 1;
  for (int i = 0; i < ORBS_LOGO_CACHE_COUNT; i++) {
    orbsLogoTextures[i] = calloc(sizeof(GSTEXTURE), 1);
    if (orbsLogoTextures[i] == NULL) {
      artCacheShutdown();
      return -1;
    }
    orbsLogoTextures[i]->Delayed = 1;
    orbsLogoTargets[i] = -1;
  }
  ee_sema_t classicSemaphore;
  ee_thread_t classicThread;
  memset(&classicSemaphore, 0, sizeof(classicSemaphore));
  classicSemaphore.init_count = 0;
  classicSemaphore.max_count = 1;
  classicArtWakeSema = CreateSema(&classicSemaphore);
  classicArtDoneSema = CreateSema(&classicSemaphore);
  if (classicArtWakeSema >= 0 && classicArtDoneSema >= 0) {
    memset(&classicThread, 0, sizeof(classicThread));
    classicThread.func = classicArtWorker;
    classicThread.stack = classicArtStack;
    classicThread.stack_size = sizeof(classicArtStack);
    classicThread.gp_reg = &_gp;
    // Stay below the UI thread so decoding never interrupts a drawn frame.
    classicThread.initial_priority = 0x21;
    classicArtStopping = 0;
    classicArtThreadId = CreateThread(&classicThread);
    if (classicArtThreadId < 0 || StartThread(classicArtThreadId, NULL) < 0) {
      if (classicArtThreadId >= 0)
        DeleteThread(classicArtThreadId);
      classicArtThreadId = -1;
      stopClassicArtWorker();
    }
  } else {
    stopClassicArtWorker();
  }
  ee_sema_t orbitSemaphore;
  ee_thread_t orbitThread;
  memset(&orbitSemaphore, 0, sizeof(orbitSemaphore));
  orbitSemaphore.init_count = 0;
  orbitSemaphore.max_count = 1;
  orbitArtWakeSema = CreateSema(&orbitSemaphore);
  orbitArtDoneSema = CreateSema(&orbitSemaphore);
  if (orbitArtWakeSema >= 0 && orbitArtDoneSema >= 0) {
    memset(&orbitThread, 0, sizeof(orbitThread));
    orbitThread.func = orbitArtWorker;
    orbitThread.stack = orbitArtStack;
    orbitThread.stack_size = sizeof(orbitArtStack);
    orbitThread.gp_reg = &_gp;
    orbitThread.initial_priority = 0x1f;
    orbitArtStopping = 0;
    orbitArtThreadId = CreateThread(&orbitThread);
    if (orbitArtThreadId < 0 || StartThread(orbitArtThreadId, NULL) < 0) {
      if (orbitArtThreadId >= 0)
        DeleteThread(orbitArtThreadId);
      orbitArtThreadId = -1;
      stopOrbitArtWorker();
    }
  } else {
    stopOrbitArtWorker();
  }
  // The case worker starts on 3D entry and is joined before cache teardown.
  ee_sema_t scrollSemaphore;
  ee_thread_t scrollThread;
  memset(&scrollSemaphore, 0, sizeof(scrollSemaphore));
  scrollSemaphore.init_count = 0;
  scrollSemaphore.max_count = 1;
  scrollArtWakeSema = CreateSema(&scrollSemaphore);
  scrollArtDoneSema = CreateSema(&scrollSemaphore);
  if (scrollArtWakeSema >= 0 && scrollArtDoneSema >= 0) {
    memset(&scrollThread, 0, sizeof(scrollThread));
    scrollThread.func = scrollArtWorker;
    scrollThread.stack = scrollArtStack;
    scrollThread.stack_size = sizeof(scrollArtStack);
    scrollThread.gp_reg = &_gp;
    scrollThread.initial_priority = 0x1f;
    scrollArtStopping = 0;
    scrollArtThreadId = CreateThread(&scrollThread);
    if (scrollArtThreadId < 0 || StartThread(scrollArtThreadId, NULL) < 0) {
      if (scrollArtThreadId >= 0)
        DeleteThread(scrollArtThreadId);
      scrollArtThreadId = -1;
      stopScrollArtWorker();
    }
  } else {
    stopScrollArtWorker();
  }
  ee_sema_t semaphore;
  ee_thread_t thread;
  memset(&semaphore, 0, sizeof(semaphore));
  semaphore.init_count = 0;
  semaphore.max_count = 1;
  collectionArtWakeSema = CreateSema(&semaphore);
  collectionArtDoneSema = CreateSema(&semaphore);
  if (collectionArtWakeSema < 0 || collectionArtDoneSema < 0) {
    stopCollectionArtWorker();
    return 0; // Collection can still use the synchronous loader.
  }
  memset(&thread, 0, sizeof(thread));
  thread.func = collectionArtWorker;
  thread.stack = collectionArtStack;
  thread.stack_size = sizeof(collectionArtStack);
  thread.gp_reg = &_gp;
  // Hidden preloads yield to the interface, music and List artwork.
  thread.initial_priority = COLLECTION_ART_BACKGROUND_PRIORITY;
  collectionArtStopping = 0;
  collectionArtThreadId = CreateThread(&thread);
  if (collectionArtThreadId < 0 || StartThread(collectionArtThreadId, NULL) < 0) {
    if (collectionArtThreadId >= 0)
      DeleteThread(collectionArtThreadId);
    collectionArtThreadId = -1;
    stopCollectionArtWorker();
  }
  return 0;
}

static void releaseClassicTextureVRAM(GSTEXTURE *texture) {
  // Invalidate only marks an upload dirty; the manager keeps the old block.
  // A replacement PNG may be larger, so release that block before decoding.
  gsKit_TexManager_free(gsGlobal, texture);
  texture->Vram = 0;
  texture->VramClut = 0;
}

static int loadCoverArtInto(struct DeviceMapEntry *device, char *titleID,
                            GSTEXTURE *texture) {
  if (device->metadev) { // Fallback to metadata device
    device = device->metadev;
  }
  // Reuse line buffer for building texture path
  snprintf(artPathBuffer, 255, "%s%s/%s_COV.png", device->mountpoint, artPath, titleID);
  releaseClassicTextureVRAM(texture);
  free(texture->Mem);
  texture->Mem = NULL;
  free(texture->Clut);
  texture->Clut = NULL;
  if (decodeCoverPNGTextureRGBA(gsGlobal, texture, artPathBuffer, NULL)) {
    return -1;
  }
  bindTextureSafe(gsGlobal, texture);
  // Retain the decoded source in EE RAM. If the texture manager evicts the
  // cover while binding fonts or disc art, a later bind can safely re-upload it.
  return 0;
}

int loadCoverArt(struct DeviceMapEntry *device, char *titleID) {
  return loadCoverArtInto(device, titleID, coverTexture);
}

int loadNextClassicCoverArt(struct DeviceMapEntry *device, char *titleID) {
  GSTEXTURE *previous;
  int result = loadCoverArtInto(device, titleID, classicPreviousCoverTexture);
  previous = coverTexture;
  coverTexture = classicPreviousCoverTexture;
  classicPreviousCoverTexture = previous;
  return result;
}

void releaseClassicArtVRAM(void) {
  GSTEXTURE *textures[] = {coverTexture, classicPreviousCoverTexture, discTexture};
  for (int i = 0; i < 3; i++) {
    if (textures[i] != NULL)
      releaseClassicTextureVRAM(textures[i]);
  }
}

// OPL Manager stores transparent disc-label artwork as ART/<TITLE_ID>_ICO.png.
int loadDiscArt(struct DeviceMapEntry *device, char *titleID) {
  if (device->metadev) {
    device = device->metadev;
  }
  snprintf(artPathBuffer, 255, "%s%s/%s_ICO.png", device->mountpoint, artPath, titleID);
  releaseClassicTextureVRAM(discTexture);
  free(discTexture->Mem);
  discTexture->Mem = NULL;
  free(discTexture->Clut);
  discTexture->Clut = NULL;
  if (loadPNGTextureRGBA(gsGlobal, discTexture, artPathBuffer)) {
    return -1;
  }
  discTexture->Filter = GS_FILTER_LINEAR;
  return 0;
}

static void clearClassicArtJob(void) {
  free(classicArtJob.cover.Mem);
  free(classicArtJob.cover.Clut);
  free(classicArtJob.disc.Mem);
  free(classicArtJob.disc.Clut);
  memset(&classicArtJob.cover, 0, sizeof(classicArtJob.cover));
  memset(&classicArtJob.disc, 0, sizeof(classicArtJob.disc));
  classicArtJob.state = 0;
}

static void classicArtWorker(void) {
  while (1) {
    WaitSema(classicArtWakeSema);
    if (classicArtStopping)
      break;
    classicArtJob.coverResult = decodeCoverPNGTextureRGBA(gsGlobal, &classicArtJob.cover,
                                                          classicArtJob.coverPath, NULL);
    if (!classicArtPending || classicArtJob.generation != classicArtGeneration) {
      clearClassicArtJob();
      continue;
    }
    classicArtJob.discResult = decodePNGTextureRGBA(gsGlobal, &classicArtJob.disc,
                                                    classicArtJob.discPath);
    if (classicArtJob.coverResult != 0 || classicArtJob.cover.Mem == NULL ||
        classicArtJob.cover.Width <= 0 || classicArtJob.cover.Height <= 0) {
      free(classicArtJob.cover.Mem);
      free(classicArtJob.cover.Clut);
      memset(&classicArtJob.cover, 0, sizeof(classicArtJob.cover));
      classicArtJob.coverResult = -1;
    }
    if (classicArtJob.discResult != 0 || classicArtJob.disc.Mem == NULL ||
        classicArtJob.disc.Width <= 0 || classicArtJob.disc.Height <= 0) {
      free(classicArtJob.disc.Mem);
      free(classicArtJob.disc.Clut);
      memset(&classicArtJob.disc, 0, sizeof(classicArtJob.disc));
      classicArtJob.discResult = -1;
    }
    if (!classicArtPending || classicArtJob.generation != classicArtGeneration) {
      clearClassicArtJob();
      continue;
    }
    __asm__ __volatile__("" ::: "memory");
    classicArtJob.state = 2;
  }
  SignalSema(classicArtDoneSema);
  ExitThread();
}

static void stopClassicArtWorker(void) {
  if (classicArtThreadId >= 0) {
    classicArtStopping = 1;
    SignalSema(classicArtWakeSema);
    WaitSema(classicArtDoneSema);
    deleteFinishedWorker(classicArtThreadId);
    classicArtThreadId = -1;
  }
  if (classicArtWakeSema >= 0)
    DeleteSema(classicArtWakeSema);
  if (classicArtDoneSema >= 0)
    DeleteSema(classicArtDoneSema);
  classicArtWakeSema = classicArtDoneSema = -1;
  clearClassicArtJob();
}

static void queueClassicArtJob(void) {
  classicArtJob.generation = classicArtGeneration;
  snprintf(classicArtJob.coverPath, sizeof(classicArtJob.coverPath), "%s", classicCoverPath);
  snprintf(classicArtJob.discPath, sizeof(classicArtJob.discPath), "%s", classicDiscPath);
  classicArtJob.state = 1;
  SignalSema(classicArtWakeSema);
}

int requestClassicArt(struct DeviceMapEntry *device, char *titleID) {
  char coverPath[sizeof(classicCoverPath)];
  char discPath[sizeof(classicDiscPath)];
  int coverLength;
  int discLength;
  if (classicArtThreadId < 0 || device == NULL || titleID == NULL)
    return -1;
  if (device->metadev)
    device = device->metadev;
  if (device->mountpoint == NULL)
    return -1;
  coverLength = snprintf(coverPath, sizeof(coverPath), "%s%s/%s_COV.png",
                         device->mountpoint, artPath, titleID);
  discLength = snprintf(discPath, sizeof(discPath), "%s%s/%s_ICO.png",
                        device->mountpoint, artPath, titleID);
  if (coverLength < 0 || coverLength >= (int)sizeof(coverPath) ||
      discLength < 0 || discLength >= (int)sizeof(discPath))
    return -1;
  // Keep a decoded prefetch when Classic requests the same title on entry.
  if (classicArtPending && !strcmp(classicCoverPath, coverPath) &&
      !strcmp(classicDiscPath, discPath))
    return 0;
  if (classicArtJob.state == 2)
    clearClassicArtJob();
  strcpy(classicCoverPath, coverPath);
  strcpy(classicDiscPath, discPath);
  classicArtGeneration++;
  classicArtPending = 1;
  if (classicArtJob.state == 0)
    queueClassicArtJob();
  return 0;
}

void pumpClassicArtPrefetch(void) {
  if (classicArtPending && classicArtJob.state == 0)
    queueClassicArtJob();
}

void cancelClassicArt(void) {
  classicArtGeneration++;
  classicArtPending = 0;
  if (classicArtJob.state == 2)
    clearClassicArtJob();
}

static void adoptClassicTexture(GSTEXTURE *destination, GSTEXTURE *decoded) {
  releaseClassicTextureVRAM(destination);
  free(destination->Mem);
  free(destination->Clut);
  *destination = *decoded;
  memset(decoded, 0, sizeof(*decoded));
  destination->Delayed = 1;
  destination->Vram = 0;
  destination->VramClut = 0;
}

int serviceClassicArt(int *coverAvailable, int *discAvailable) {
  int finished = 0;
  if (classicArtJob.state == 2) {
    __asm__ __volatile__("" ::: "memory");
    if (classicArtPending && classicArtJob.generation == classicArtGeneration) {
      GSTEXTURE *previous = coverTexture;
      *coverAvailable = classicArtJob.coverResult == 0;
      *discAvailable = classicArtJob.discResult == 0;
      adoptClassicTexture(classicPreviousCoverTexture, &classicArtJob.cover);
      coverTexture = classicPreviousCoverTexture;
      classicPreviousCoverTexture = previous;
      adoptClassicTexture(discTexture, &classicArtJob.disc);
      discTexture->Filter = GS_FILTER_LINEAR;
      classicArtPending = 0;
      finished = 1;
    }
    clearClassicArtJob();
  }
  if (classicArtPending && classicArtJob.state == 0)
    queueClassicArtJob();
  return finished;
}

// Slots have independent GS textures and resolution levels. Only the drawing
// thread attaches or detaches the three immutable pixel buffers as a unit.
static CollectionArtPixels collectionSlotPixels(int i) {
  return (CollectionArtPixels){psbbnCoverSourcePixels[i], collectionCoverPreviewPixels[i],
      collectionCoverThumbnailPixels[i], psbbnCoverSourceWidth[i], psbbnCoverSourceHeight[i], 0};
}

static int activeCollectionCover(const char *path) {
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++)
    if (psbbnCoverSourcePixels[i] && !strcmp(collectionCoverKeys[i], path))
      return i;
  return -1;
}

static int collectionPixelsInUse(const void *source) {
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++)
    if (psbbnCoverSourcePixels[i] == source) return 1;
  return 0;
}

static void clearCollectionCoverSlot(int cacheIdx, int retain) {
  GSTEXTURE *texture = psbbnCoverTextures[cacheIdx];
  CollectionArtPixels pixels = collectionSlotPixels(cacheIdx);
  if (texture->Mem != NULL && texture->Mem != pixels.source &&
      texture->Mem != pixels.thumbnail && texture->Mem != pixels.preview)
    free(texture->Mem);
  texture->Mem = NULL;
  psbbnCoverSourcePixels[cacheIdx] = NULL;
  collectionCoverThumbnailPixels[cacheIdx] = NULL;
  collectionCoverPreviewPixels[cacheIdx] = NULL;
  psbbnCoverSourceWidth[cacheIdx] = 0;
  psbbnCoverSourceHeight[cacheIdx] = 0;
  psbbnCoverLoaded[cacheIdx] = 0;
  collectionCoverAttempted[cacheIdx] = 0;
  collectionCoverResolved[cacheIdx] = 0;
  collectionCoverResidentLevel[cacheIdx] = 0;

  // The ten slots are the complete set of live references, even after a
  // rotation or filter remap. Only the last slot can transfer or free them.
  if (pixels.source && !collectionPixelsInUse(pixels.source)) {
    if (retain) {
      pixels.bytes = (size_t)gsKit_texture_size(pixels.width, pixels.height, GS_PSM_CT32) +
          (PSBBN_PREVIEW_SIZE * PSBBN_PREVIEW_SIZE +
           PSBBN_THUMBNAIL_SIZE * PSBBN_THUMBNAIL_SIZE) * sizeof(PSBBNPixel);
      collectionArtReusePut(&collectionReuseCache, collectionCoverKeys[cacheIdx], &pixels);
    }
    // A successful transfer clears all three pointers.
    free(pixels.source);
    free(pixels.thumbnail);
    free(pixels.preview);
  }
  collectionCoverKeys[cacheIdx][0] = '\0';
}

static void releasePSBBNCoverCacheEntry(int cacheIdx) {
  GSTEXTURE *texture = psbbnCoverTextures[cacheIdx];
  if (texture->Vram != 0)
    gsKit_TexManager_free(gsGlobal, texture);
  texture->Vram = 0;
  clearCollectionCoverSlot(cacheIdx, 1);
}

// PSBBN jacket art fades into the scene instead of sitting inside a hard
// rectangular card. Apply the feather once to the decoded EE-RAM pixels so it
// is inherited by both the focused texture and the runtime thumbnails.
static void featherPSBBNCoverEdges(GSTEXTURE *texture) {
  PSBBNPixel *pixels = (PSBBNPixel *)texture->Mem;
  int shortestSide = (texture->Width < texture->Height) ? texture->Width : texture->Height;
  int featherWidth = shortestSide * 7 / 100;

  if (pixels == NULL || featherWidth < 2)
    return;

  // Each inset rectangle has one smoothstep weight. Visit each edge pixel
  // once, skipping both the opaque interior and the already processed corners.
  int width = texture->Width, height = texture->Height;
  for (int d = 0; d < featherWidth; ++d) {
    int progress = d * 1000 / featherWidth;
    int feather = progress * progress * (3000 - 2 * progress) / 1000000;
    PSBBNPixel *top = pixels + d * width;
    PSBBNPixel *bottom = pixels + (height - 1 - d) * width;
    for (int x = d; x < width - d; ++x) {
      top[x].a = 128 - (128 - top[x].a) * feather / 1000;
      bottom[x].a = 128 - (128 - bottom[x].a) * feather / 1000;
    }
    for (PSBBNPixel *row = top + width; row < bottom; row += width) {
      int right = width - 1 - d;
      row[d].a = 128 - (128 - row[d].a) * feather / 1000;
      row[right].a = 128 - (128 - row[right].a) * feather / 1000;
    }
  }
}

static void prepareCollectionCoverAlpha(GSTEXTURE *texture,int genreCover) {
  if(!genreCover) {
    featherPSBBNCoverEdges(texture);
    return;
  }
  // The PNG/cache path stores inverse GS alpha (opaque=0, clear=128).
  // Genres uses conventional source-alpha blending for its animated planes.
  // Convert before thumbnails are made; retain List artwork's original edges.
  PSBBNPixel *pixels=(PSBBNPixel *)texture->Mem;
  for(int i=0;i<texture->Width*texture->Height;i++)pixels[i].a=128-pixels[i].a;
}

static PSBBNPixel *createArtThumbnail(const PSBBNPixel *source, int width, int height,
                                      int thumbWidth, int thumbHeight) {
  size_t bytes = gsKit_texture_size(thumbWidth, thumbHeight, GS_PSM_CT32);
  PSBBNPixel *thumbnail = memalign(128, bytes);
  if (thumbnail == NULL)
    return NULL;
  memset(thumbnail, 0, bytes);
  for (int y = 0; y < thumbHeight; y++) {
    int sourceY1 = y * height / thumbHeight;
    int sourceY2 = (y + 1) * height / thumbHeight;
    if (sourceY2 <= sourceY1)
      sourceY2 = sourceY1 + 1;
    for (int x = 0; x < thumbWidth; x++) {
      int sourceX1 = x * width / thumbWidth;
      int sourceX2 = (x + 1) * width / thumbWidth;
      int red = 0, green = 0, blue = 0, alpha = 0, samples = 0;
      if (sourceX2 <= sourceX1)
        sourceX2 = sourceX1 + 1;
      for (int sourceY = sourceY1; sourceY < sourceY2; sourceY++) {
        for (int sourceX = sourceX1; sourceX < sourceX2; sourceX++) {
          PSBBNPixel pixel = source[sourceY * width + sourceX];
          red += pixel.r;
          green += pixel.g;
          blue += pixel.b;
          alpha += pixel.a;
          samples++;
        }
      }
      thumbnail[y * thumbWidth + x].r = red / samples;
      thumbnail[y * thumbWidth + x].g = green / samples;
      thumbnail[y * thumbWidth + x].b = blue / samples;
      thumbnail[y * thumbWidth + x].a = alpha / samples;
    }
  }
  return thumbnail;
}

// Scroll artwork shares GS VRAM with two framebuffers, the depth buffer,
// the font, and the System Configuration capture. gsKit's texture manager
// loops forever if asked to bind a texture larger than its entire pool.
static int fitScrollArtToVram(GSTEXTURE *texture, int kind) {
  // The shared PNG decoder already applies Classic's safe VRAM budget.
  // Preserve that detail for the focal cover; only previews need a second cap.
  if (kind == SCROLL_JOB_COVER)
    return 0;
  const int maxWidth = 256;
  const int maxHeight = 128;
  const u32 reserve = 65536U;
  const u32 available = 4U * 1024U * 1024U - gsGlobal->CurrentPointer;
  int width = texture->Width;
  int height = texture->Height;
  if (width > maxWidth) {
    height = (int)((int64_t)height * maxWidth / width);
    width = maxWidth;
  }
  if (height > maxHeight) {
    width = (int)((int64_t)width * maxHeight / height);
    height = maxHeight;
  }
  if (width < 1) width = 1;
  if (height < 1) height = 1;
  while (width > 1 && height > 1 &&
         gsKit_texture_size(width, height, GS_PSM_CT32) + reserve > available) {
    width /= 2;
    height /= 2;
  }
  if (gsKit_texture_size(width, height, GS_PSM_CT32) > available)
    return -1;
  if (width != texture->Width || height != texture->Height) {
    PSBBNPixel *pixels = createArtThumbnail((const PSBBNPixel *)texture->Mem,
                                             texture->Width, texture->Height,
                                             width, height);
    if (pixels == NULL)
      return -1;
    free(texture->Mem);
    texture->Mem = (u32 *)pixels;
    texture->Width = width;
    texture->Height = height;
  }
  return 0;
}

static PSBBNPixel *createPSBBNThumbnail(const PSBBNPixel *source, int width, int height,
                                      int size) {
  if (width != size * 2 || height != size * 2)
    return createArtThumbnail(source, width, height, size, size);

  // The common 256 -> 128 -> 64 chain always has four samples per pixel.
  // Keep the same integer truncation as the general area filter.
  size_t bytes = gsKit_texture_size(size, size, GS_PSM_CT32);
  PSBBNPixel *thumbnail = memalign(128, bytes);
  if (!thumbnail) return NULL;
  size_t used = (size_t)size * size * sizeof(*thumbnail);
  if (bytes > used) memset((uint8_t *)thumbnail + used, 0, bytes - used);
  for (int y = 0; y < size; ++y) {
    const PSBBNPixel *a = source + 2 * y * width;
    const PSBBNPixel *b = a + width;
    PSBBNPixel *out = thumbnail + y * size;
    for (int x = 0; x < size; ++x, a += 2, b += 2) {
      out[x].r = (a[0].r + a[1].r + b[0].r + b[1].r) >> 2;
      out[x].g = (a[0].g + a[1].g + b[0].g + b[1].g) >> 2;
      out[x].b = (a[0].b + a[1].b + b[0].b + b[1].b) >> 2;
      out[x].a = (a[0].a + a[1].a + b[0].a + b[1].a) >> 2;
    }
  }
  return thumbnail;
}

// Keep the source aspect in every cached case thumbnail. Style changes then
// reuse the same pixels; the renderer fits them into the chosen case insert.
static void caseThumbnailSize(int sourceWidth, int sourceHeight, int *width, int *height) {
  *width = CASE_THUMBNAIL_WIDTH;
  *height = (int)((int64_t)sourceHeight * *width / sourceWidth);
  if (*height > CASE_THUMBNAIL_HEIGHT) {
    *height = CASE_THUMBNAIL_HEIGHT;
    *width = (int)((int64_t)sourceWidth * *height / sourceHeight);
  }
  if (*width < 1) *width = 1;
  if (*height < 1) *height = 1;
}

static size_t collectionTextureBytes(int width, int height) {
  return gsKit_texture_size(width, height, GS_PSM_CT32);
}

static size_t collectionTexturePoolCapacity(void) {
  const size_t vramBytes = 4U * 1024U * 1024U;
  return gsGlobal->CurrentPointer < vramBytes ?
      vramBytes - gsGlobal->CurrentPointer : 0;
}

static int fitPSBBNCoverToBudget(GSTEXTURE *texture) {
  int width = texture->Width, height = texture->Height;
  size_t budget = collectionArtSourceBudget(collectionTexturePoolCapacity());
  int result = collectionArtFitResolution(&width, &height, budget,
                                          collectionTextureBytes);
  if (result <= 0)
    return result;
  PSBBNPixel *pixels = createArtThumbnail((const PSBBNPixel *)texture->Mem,
      texture->Width, texture->Height, width, height);
  if (pixels == NULL)
    return -1;
  free(texture->Mem);
  texture->Mem = (u32 *)pixels;
  texture->Width = width;
  texture->Height = height;
  return 0;
}

// Orbit keeps the decoded source and both smaller sizes in EE RAM, so a cover
// can change resolution without resampling it on the drawing thread.
static int collectionArtworkPath(struct DeviceMapEntry *device,const char *titleID,
                                 char *path,size_t capacity) {
  if(!device || !titleID)return -1;
  if(device->metadev)device=device->metadev;
  if(!device->mountpoint)return -1;
  int length=snprintf(path,capacity,"%s%s/%s%s",device->mountpoint,
      genreCoverArt?artPath:psbbnArtPath,titleID,genreCoverArt?"_COV.png":".png");
  return length>=0 && (size_t)length<capacity?0:-1;
}

static int reuseCollectionCover(int cacheIdx, const char *path);
static void setCollectionCoverResidentSize(int cacheIdx, int level);

static int loadPSBBNCoverArt(struct DeviceMapEntry *device, char *titleID, int cacheIdx, int selected) {
  GSTEXTURE *texture = psbbnCoverTextures[cacheIdx];

  if (collectionArtworkPath(device, titleID, artPathBuffer, sizeof(artPathBuffer))) {
    releasePSBBNCoverCacheEntry(cacheIdx);
    return -1;
  }
  if (reuseCollectionCover(cacheIdx, artPathBuffer)) {
    setCollectionCoverResidentSize(cacheIdx, selected ? 2 : 0);
    return 0;
  }
  releasePSBBNCoverCacheEntry(cacheIdx);
  if (decodeCoverPNGTextureRGBA(gsGlobal, texture, artPathBuffer, NULL) ||
      texture->Mem == NULL || texture->Width <= 0 || texture->Height <= 0 ||
      fitPSBBNCoverToBudget(texture) < 0) {
    releasePSBBNCoverCacheEntry(cacheIdx);
    return -1;
  }

  prepareCollectionCoverAlpha(texture,genreCoverArt);
  PSBBNPixel *preview = createPSBBNThumbnail((const PSBBNPixel *)texture->Mem,
                                               texture->Width, texture->Height,
                                               PSBBN_PREVIEW_SIZE);
  PSBBNPixel *thumbnail = preview != NULL ?
      createPSBBNThumbnail(preview, PSBBN_PREVIEW_SIZE, PSBBN_PREVIEW_SIZE,
                           PSBBN_THUMBNAIL_SIZE) : NULL;
  if (thumbnail == NULL) {
    free(preview);
    releasePSBBNCoverCacheEntry(cacheIdx);
    return -1;
  }
  psbbnCoverSourcePixels[cacheIdx] = texture->Mem;
  psbbnCoverSourceWidth[cacheIdx] = texture->Width;
  psbbnCoverSourceHeight[cacheIdx] = texture->Height;
  collectionCoverThumbnailPixels[cacheIdx] = thumbnail;
  collectionCoverPreviewPixels[cacheIdx] = preview;
  texture->Mem = selected ? psbbnCoverSourcePixels[cacheIdx] : thumbnail;
  texture->Width = selected ? psbbnCoverSourceWidth[cacheIdx] : PSBBN_THUMBNAIL_SIZE;
  texture->Height = selected ? psbbnCoverSourceHeight[cacheIdx] : PSBBN_THUMBNAIL_SIZE;
  texture->PSM = GS_PSM_CT32;
  texture->Filter = GS_FILTER_LINEAR;
  texture->Delayed = 1;
  texture->VramClut = 0;
  psbbnCoverLoaded[cacheIdx] = 1;
  collectionCoverResidentLevel[cacheIdx] = selected ? 2 : 0;
  snprintf(collectionCoverKeys[cacheIdx], sizeof(collectionCoverKeys[cacheIdx]), "%s", artPathBuffer);
  // Upload when drawn, including synchronous fallback loads made while the
  // splash owns rendering. Prepared hidden covers need only ordinary RAM.
  return 0;
}

static int collectionTitleArtworkPath(TargetList *titles, int targetIdx,
                                      char *path, size_t capacity) {
  Target *target = getTargetByIdx(titles, targetIdx);
  return target?collectionArtworkPath(target->device,target->id,path,capacity):-1;
}

static int collectionCoverPath(TargetList *titles, int selectedTitleIdx, int cacheIdx,
                               char *path, size_t capacity) {
  int targetIdx = lunaNavWrap(titles->total, selectedTitleIdx + cacheIdx - PSBBN_COVER_CACHE_FOCUS);
  return collectionTitleArtworkPath(titles, targetIdx, path, capacity);
}

static void appendCollectionDemand(TargetList *titles, int targetIdx, int *count) {
  char path[COLLECTION_ART_PATH];
  if (collectionTitleArtworkPath(titles, targetIdx, path, sizeof(path)) < 0) return;
  for (int i = 0; i < *count; i++)
    if (!strcmp(collectionDemandPaths[i], path)) return;
  strcpy(collectionDemandPaths[(*count)++], path);
}

static void planCollectionPrefetch(TargetList *titles, int selectedTitleIdx, int direction) {
  if (!collectionArtForeground || titles == NULL || titles->total <= 0) {
    if (collectionReuseCache.forward) collectionArtReusePlan(&collectionReuseCache, NULL, 0);
    collectionPrefetchTitles = NULL;
    return;
  }
  direction = direction < 0 ? -1 : 1;
  if (collectionReuseCache.forward && titles == collectionPrefetchTitles &&
      selectedTitleIdx == collectionPrefetchSelected && titles->total == collectionPrefetchTotal &&
      direction == collectionPrefetchDirection && collectionArtGeneration == collectionPrefetchGeneration)
    return;
  uint8_t priority[PSBBN_COVER_CACHE_COUNT];
  collectionArtPriority(priority, direction, 0, 0);
  int count = 0;
  // Active covers have first claim; remaining space prepares both directions.
  for (int p = 0; p < PSBBN_COVER_CACHE_COUNT; p++)
    appendCollectionDemand(titles, lunaNavWrap(titles->total,
        selectedTitleIdx + priority[p] - PSBBN_COVER_CACHE_FOCUS), &count);
  for (int i = 0; i < COLLECTION_PREFETCH_COUNT; i++) {
    int target = collectionArtPrefetchIndex(titles->total, selectedTitleIdx, direction, i);
    if (target < 0) break;
    appendCollectionDemand(titles, target, &count);
  }
  collectionArtReusePlan(&collectionReuseCache, collectionDemandPaths, count);
  collectionPrefetchTitles = titles;
  collectionPrefetchSelected = selectedTitleIdx;
  collectionPrefetchTotal = titles->total;
  collectionPrefetchDirection = direction;
  collectionPrefetchGeneration = collectionArtGeneration;
}

static void cancelObsoleteCollectionArtJob(PSBBNArtJob *job, TargetList *titles,
                                           int selectedTitleIdx) {
  if (job->state != 1 || job->cancelled)
    return;
  if (job->generation == collectionArtGeneration && titles != NULL && titles->total > 0) {
    for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
      char path[255];
      if (collectionCoverPath(titles, selectedTitleIdx, i, path, sizeof(path)) == 0 &&
          strcmp(path, job->path) == 0)
        return;
    }
    if (collectionArtForeground && collectionReuseCache.forward &&
        collectionArtReuseRank(&collectionReuseCache, job->path) >= 0)
      return;
  }
  job->cancelled = 1;
}

static void cancelCollectionArtJobs(void) {
  cancelObsoleteCollectionArtJob(&collectionArtJob, NULL, 0);
  cancelObsoleteCollectionArtJob(&collectionFarArtJob, NULL, 0);
}

static void decodePSBBNArtJob(PSBBNArtJob *job) {
  GSTEXTURE decoded = {0};
  PSBBNPixel *preview = NULL, *thumbnail = NULL;
  job->result = -1;
  if (job->cancelled ||
      decodeCoverPNGTextureRGBA(gsGlobal, &decoded, job->path, &job->cancelled) != 0 ||
      job->cancelled || decoded.Mem == NULL || decoded.Width <= 0 || decoded.Height <= 0)
    goto finished;
  if (fitPSBBNCoverToBudget(&decoded) < 0 || job->cancelled)
    goto finished;
  prepareCollectionCoverAlpha(&decoded,job->genreCover);
  if (job->cancelled)
    goto finished;
  preview = createPSBBNThumbnail((const PSBBNPixel *)decoded.Mem,
                                  decoded.Width, decoded.Height, PSBBN_PREVIEW_SIZE);
  if (preview == NULL || job->cancelled)
    goto finished;
  thumbnail = createPSBBNThumbnail(preview, PSBBN_PREVIEW_SIZE, PSBBN_PREVIEW_SIZE,
                                   PSBBN_THUMBNAIL_SIZE);
  if (thumbnail == NULL || job->cancelled)
    goto finished;

  job->sourcePixels = decoded.Mem;
  job->previewPixels = preview;
  job->sourceWidth = decoded.Width;
  job->sourceHeight = decoded.Height;
  decoded.Mem = (u32 *)thumbnail;
  decoded.Width = PSBBN_THUMBNAIL_SIZE;
  decoded.Height = PSBBN_THUMBNAIL_SIZE;
  decoded.PSM = GS_PSM_CT32;
  decoded.Filter = GS_FILTER_LINEAR;
  decoded.Delayed = 1;
  decoded.Vram = decoded.VramClut = 0;
  job->texture = decoded;
  job->result = 0;
finished:
  if (job->result != 0) {
    free(thumbnail);
    free(preview);
    free(decoded.Mem);
    free(decoded.Clut);
  }
  __asm__ __volatile__("" ::: "memory");
  job->state = 2;
}

static void collectionArtWorker(void) {
  while (1) {
    WaitSema(collectionArtWakeSema);
    if (collectionArtStopping)
      break;
    decodePSBBNArtJob(&collectionArtJob);
  }
  SignalSema(collectionArtDoneSema);
  ExitThread();
}

static void collectionFarArtWorker(void) {
  while (1) {
    WaitSema(collectionFarArtWakeSema);
    if (collectionFarArtStopping)
      break;
    decodePSBBNArtJob(&collectionFarArtJob);
  }
  SignalSema(collectionFarArtDoneSema);
  ExitThread();
}

static void orbitArtWorker(void) {
  while (1) {
    WaitSema(orbitArtWakeSema);
    if (orbitArtStopping)
      break;
    decodePSBBNArtJob(&orbitArtJob);
  }
  SignalSema(orbitArtDoneSema);
  ExitThread();
}

static void clearPSBBNArtJob(PSBBNArtJob *job) {
  free(job->texture.Mem);
  free(job->texture.Clut);
  free(job->sourcePixels);
  free(job->previewPixels);
  memset(job, 0, sizeof(*job));
}

static void stopCollectionArtWorker(void) {
  cancelObsoleteCollectionArtJob(&collectionArtJob, NULL, 0);
  if (collectionArtThreadId >= 0) {
    collectionArtStopping = 1;
    SignalSema(collectionArtWakeSema);
    WaitSema(collectionArtDoneSema);
    deleteFinishedWorker(collectionArtThreadId);
    collectionArtThreadId = -1;
  }
  if (collectionArtWakeSema >= 0)
    DeleteSema(collectionArtWakeSema);
  if (collectionArtDoneSema >= 0)
    DeleteSema(collectionArtDoneSema);
  collectionArtWakeSema = collectionArtDoneSema = -1;
  clearPSBBNArtJob(&collectionArtJob);
}

void stopCollectionFarArtWorker(TargetList *titles, int selectedTitleIdx) {
  cancelObsoleteCollectionArtJob(&collectionFarArtJob, NULL, 0);
  if (collectionFarArtThreadId >= 0) {
    collectionFarArtStopping = 1;
    SignalSema(collectionFarArtWakeSema);
    WaitSema(collectionFarArtDoneSema);
    deleteFinishedWorker(collectionFarArtThreadId);
    collectionFarArtThreadId = -1;
  }
  if (collectionFarArtWakeSema >= 0)
    DeleteSema(collectionFarArtWakeSema);
  if (collectionFarArtDoneSema >= 0)
    DeleteSema(collectionFarArtDoneSema);
  collectionFarArtWakeSema = collectionFarArtDoneSema = -1;
  collectionFarArtStartAttempted = 0;
  // Its unfinished request is eligible for the persistent worker on re-entry.
  if (collectionFarArtJob.state != 0 && titles != NULL && titles->total > 0) {
    for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
      char path[255];
      if (collectionCoverAttempted[i] && !collectionCoverResolved[i] &&
          collectionCoverPath(titles, selectedTitleIdx, i, path, sizeof(path)) == 0 &&
          strcmp(path, collectionFarArtJob.path) == 0)
        collectionCoverAttempted[i] = 0;
    }
  }
  clearPSBBNArtJob(&collectionFarArtJob);
}

void setCollectionArtForeground(int foreground) {
  foreground = foreground != 0;
  if (collectionArtForeground == foreground)
    return;
  collectionArtForeground = foreground;
  collectionPrefetchTitles = NULL;
  if (!foreground) {
    if (collectionArtJob.prefetch) collectionArtJob.cancelled = 1;
    if (collectionFarArtJob.prefetch) collectionFarArtJob.cancelled = 1;
    collectionArtReusePlan(&collectionReuseCache, NULL, 0);
  }
  const int priority = foreground ? COLLECTION_ART_FOREGROUND_PRIORITY :
                                    COLLECTION_ART_BACKGROUND_PRIORITY;
  if (collectionArtThreadId >= 0)
    (void)ChangeThreadPriority(collectionArtThreadId, priority);
  if (collectionFarArtThreadId >= 0)
    (void)ChangeThreadPriority(collectionFarArtThreadId, priority);
}

static void startCollectionFarArtWorker(void) {
  if (!collectionArtForeground || collectionFarArtStartAttempted || collectionArtThreadId < 0)
    return;
  collectionFarArtStartAttempted = 1;
  ee_sema_t semaphore;
  ee_thread_t thread;
  memset(&semaphore, 0, sizeof(semaphore));
  semaphore.init_count = 0;
  semaphore.max_count = 1;
  collectionFarArtWakeSema = CreateSema(&semaphore);
  collectionFarArtDoneSema = CreateSema(&semaphore);
  if (collectionFarArtWakeSema < 0 || collectionFarArtDoneSema < 0) {
    stopCollectionFarArtWorker(NULL, 0);
    collectionFarArtStartAttempted = 1;
    return;
  }
  memset(&thread, 0, sizeof(thread));
  thread.func = collectionFarArtWorker;
  thread.stack = collectionFarArtStack;
  thread.stack_size = sizeof(collectionFarArtStack);
  thread.gp_reg = &_gp;
  thread.initial_priority = COLLECTION_ART_FOREGROUND_PRIORITY;
  collectionFarArtStopping = 0;
  collectionFarArtThreadId = CreateThread(&thread);
  if (collectionFarArtThreadId < 0 || StartThread(collectionFarArtThreadId, NULL) < 0) {
    if (collectionFarArtThreadId >= 0)
      DeleteThread(collectionFarArtThreadId);
    collectionFarArtThreadId = -1;
    stopCollectionFarArtWorker(NULL, 0);
    collectionFarArtStartAttempted = 1;
  }
}

static void stopOrbitArtWorker(void) {
  if (orbitArtThreadId >= 0) {
    orbitArtStopping = 1;
    SignalSema(orbitArtWakeSema);
    WaitSema(orbitArtDoneSema);
    deleteFinishedWorker(orbitArtThreadId);
    orbitArtThreadId = -1;
  }
  if (orbitArtWakeSema >= 0)
    DeleteSema(orbitArtWakeSema);
  if (orbitArtDoneSema >= 0)
    DeleteSema(orbitArtDoneSema);
  orbitArtWakeSema = orbitArtDoneSema = -1;
  clearPSBBNArtJob(&orbitArtJob);
}

void releasePSBBNCovers(void) {
  missingFocusSince = 0;
  releaseCollectionCornerArt();
  clearOrbitCoverHandoffs();
  // Retain nearby artwork last, so a full window exceeds the reuse budget by
  // evicting distant covers rather than the selection and its moving partner.
  static const uint8_t releaseOrder[PSBBN_COVER_CACHE_COUNT] = {9, 8, 7, 0, 6, 1, 5, 2, 4, 3};
  collectionArtGeneration++;
  orbitArtGeneration++;
  cancelCollectionArtJobs();
  for (int p = 0; p < PSBBN_COVER_CACHE_COUNT; p++)
    releasePSBBNCoverCacheEntry(releaseOrder[p]);
}

void suspendCollectionCovers(void) {
  releaseCollectionCornerArt();
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    if (psbbnCoverTextures[i]->Vram != 0)
      gsKit_TexManager_free(gsGlobal, psbbnCoverTextures[i]);
    psbbnCoverTextures[i]->Vram = 0;
  }
}

void adoptOrbitCoversForCollection(void) {
  clearOrbitCoverHandoffs();
  // A pending Orbit decode cannot be adopted. Collection will request that
  // slot itself while keeping finished jackets and known missing files.
  orbitArtGeneration++;
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    if (orbitArtThreadId < 0)
      collectionCoverResolved[i] = 1;
    collectionCoverAttempted[i] = collectionCoverResolved[i];
  }
}

void adoptCollectionCoversForOrbit(void) {
  // Finished Collection jackets already occupy the same slots Orbit needs.
  // Let Orbit request unfinished slots while a pending Collection decode winds down.
  collectionArtGeneration++;
  cancelCollectionArtJobs();
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++)
    collectionCoverAttempted[i] = collectionCoverResolved[i];
}

void releaseGridTexture(GSTEXTURE *texture) {
  if (texture == gridSelectedTexture) {
    gridSelectedGeneration++;
    gridSelectedStatus = 0;
    gridSelectedPath[0] = '\0';
    gridSelectedLoaded = 0;
  }
  if (texture->Vram != 0)
    gsKit_TexManager_free(gsGlobal, texture);
  texture->Vram = 0;
  free(texture->Mem);
  free(texture->Clut);
  texture->Mem = NULL;
  texture->Clut = NULL;
}

void releaseOrbsArt(void) {
  scrollArtGeneration++;
  serviceScrollArt(); // Drop a completed result before its slots are released.
  releaseGridTexture(&scrollCoverTexture);
  memset(&scrollCoverTexture, 0, sizeof(scrollCoverTexture));
  scrollCoverPath[0] = scrollCoverLoadedPath[0] = '\0';
  scrollCoverResolved = scrollCoverFast = 0;
  for (int i = 0; i < ORBS_LOGO_CACHE_COUNT; i++) {
    releaseGridTexture(&scrollCarouselCovers[i].texture);
    memset(&scrollCarouselCovers[i], 0, sizeof(scrollCarouselCovers[i]));
    scrollCarouselSlots[i] = -1;
  }
  for (int i = 0; i < ORBS_LOGO_CACHE_COUNT; i++) {
    if (orbsLogoTextures[i] != NULL)
      releaseGridTexture(orbsLogoTextures[i]);
    orbsLogoLoaded[i] = 0;
    orbsLogoTargets[i] = -1;
    orbsLogoResolved[i] = 0;
  }
}

static int gameTitleLogoPath(Target *target, char *path, size_t capacity) {
  struct DeviceMapEntry *device;
  if (target == NULL || target->device == NULL || target->id == NULL)
    return -1;
  device = target->device->metadev ? target->device->metadev : target->device;
  if (device->mountpoint == NULL)
    return -1;
  int length = snprintf(path, capacity, "%s%s/%s_LGO.png",
                        device->mountpoint, artPath, target->id);
  return length >= 0 && length < (int)capacity ? 0 : -1;
}

static int trimGameTitleLogo(GSTEXTURE *texture) {
  PSBBNPixel *pixels = (PSBBNPixel *)texture->Mem;
  const int stride = texture->Width, rows = texture->Height;
  int left = stride, top = rows, right = 0, bottom = 0;
  for (int y = 0; y < rows; y++) {
    for (int x = 0; x < stride; x++) {
      PSBBNPixel *pixel = &pixels[y * stride + x];
      // The hub uses conventional source-alpha blending.
      pixel->a = 128 - pixel->a;
      if (!pixel->a) continue;
      if (x < left) left = x;
      if (x >= right) right = x + 1;
      if (y < top) top = y;
      if (y >= bottom) bottom = y + 1;
    }
  }
  if (left >= right) return 0;

  // Retain one transparent texel around the artwork for linear filtering.
  if (left > 0) left--;
  if (top > 0) top--;
  if (right < stride) right++;
  if (bottom < rows) bottom++;
  const int width = right - left, height = bottom - top;
  if (width == stride && height == rows) return 1;
  for (int y = 0; y < height; y++)
    memmove(pixels + y * width, pixels + (top + y) * stride + left, width * sizeof(*pixels));
  texture->Width = width;
  texture->Height = height;
  texture->TBW = 0;
  return 1;
}

void loadGameTitleLogoArt(Target *target, GSTEXTURE *texture) {
  char path[255];
  if (gameTitleLogoPath(target, path, sizeof(path)) || decodePNGTextureRGBA(gsGlobal, texture, path) ||
      !texture->Mem || texture->PSM != GS_PSM_CT32 || !texture->Width || !texture->Height) {
    releaseGridTexture(texture);
    return;
  }
  float scale = fminf(384.0f / texture->Width, 128.0f / texture->Height);
  if (scale < 1) {
    int width = (int)fmaxf(1, texture->Width * scale);
    int height = (int)fmaxf(1, texture->Height * scale);
    PSBBNPixel *resized = createArtThumbnail((const PSBBNPixel *)texture->Mem,
        texture->Width, texture->Height, width, height);
    if (!resized) {
      releaseGridTexture(texture);
      return;
    }
    free(texture->Mem);
    texture->Mem = (u32 *)resized;
    texture->Width = width;
    texture->Height = height;
  }
  texture->Filter = GS_FILTER_LINEAR;
  if (!trimGameTitleLogo(texture) || !bindTextureSafe(gsGlobal, texture))
    releaseGridTexture(texture);
}

static int queueScrollArt(Target *target, int targetIdx) {
  if (scrollArtJob.state != 0)
    return 0;
  if (gameTitleLogoPath(target, scrollArtJob.path, sizeof(scrollArtJob.path)) < 0)
    return -1;
  scrollArtJob.targetIdx = targetIdx;
  scrollArtJob.kind = SCROLL_JOB_LOGO;
  scrollArtJob.generation = scrollArtGeneration;
  scrollArtJob.state = 1;
  SignalSema(scrollArtWakeSema);
  return 1;
}

GSTEXTURE *getScrollCoverTexture(int *resolved) {
  *resolved = scrollCoverResolved;
  if (scrollCoverFast || scrollCoverTexture.Mem == NULL ||
      strcmp(scrollCoverLoadedPath, scrollCoverPath))
    return NULL;
  return &scrollCoverTexture;
}

void refreshScrollCover(Target *target, int fastScrolling, uint32_t now) {
  char path[255] = {0};
  struct DeviceMapEntry *device = target != NULL ? target->device : NULL;
  if (device != NULL && device->metadev != NULL)
    device = device->metadev;
  int length = -1;
  if (device != NULL && device->mountpoint != NULL && target->id != NULL)
    length = snprintf(path, sizeof(path), "%s/ART/%s_COV.png",
                       device->mountpoint, target->id);
  if (length < 0 || length >= (int)sizeof(path)) {
    releaseGridTexture(&scrollCoverTexture);
    memset(&scrollCoverTexture, 0, sizeof(scrollCoverTexture));
    scrollCoverPath[0] = scrollCoverLoadedPath[0] = '\0';
    scrollCoverResolved = 1;
    return;
  }
  if (strcmp(path, scrollCoverPath)) {
    snprintf(scrollCoverPath, sizeof(scrollCoverPath), "%s", path);
    scrollCoverResolved = 0;
    scrollCoverDueMs = now + SCROLL_COVER_SETTLE_MS;
  }
  scrollCoverFast = fastScrolling;
  if (fastScrolling) {
    scrollCoverDueMs = now + SCROLL_COVER_SETTLE_MS;
    return;
  }
  if (!strcmp(path, scrollCoverLoadedPath)) {
    scrollCoverResolved = 1;
    return;
  }
  if (scrollCoverResolved || (int32_t)(now - scrollCoverDueMs) < 0 ||
      scrollArtJob.state != 0)
    return;
  if (scrollArtThreadId < 0) {
    scrollCoverResolved = 1;
    return;
  }
  scrollArtJob.kind = SCROLL_JOB_COVER;
  snprintf(scrollArtJob.path, sizeof(scrollArtJob.path), "%s", path);
  scrollArtJob.generation = scrollArtGeneration;
  scrollArtJob.state = 1;
  SignalSema(scrollArtWakeSema);
}

static int scrollCarouselPath(Target *target, char *path, size_t capacity) {
  struct DeviceMapEntry *device = target != NULL ? target->device : NULL;
  if (device != NULL && device->metadev != NULL)
    device = device->metadev;
  if (device == NULL || device->mountpoint == NULL || target->id == NULL)
    return -1;
  int length = snprintf(path, capacity, "%s/ART/%s_COV.png", device->mountpoint, target->id);
  return length >= 0 && length < (int)capacity ? 0 : -1;
}

GSTEXTURE *getScrollCarouselCover(int cacheIdx, int *resolved) {
  *resolved = 0;
  if (cacheIdx < 0 || cacheIdx >= ORBS_LOGO_CACHE_COUNT)
    return NULL;
  int slot = scrollCarouselSlots[cacheIdx];
  if (slot < 0)
    return NULL;
  *resolved = scrollCarouselCovers[slot].resolved;
  return scrollCarouselCovers[slot].texture.Mem != NULL ?
      &scrollCarouselCovers[slot].texture : NULL;
}

void refreshScrollCarouselCovers(TargetList *titles, int selectedTitleIdx, int fastScrolling) {
  char wanted[ORBS_LOGO_CACHE_COUNT][255] = {{0}};
  for (int i = 0; i < ORBS_LOGO_CACHE_COUNT; i++) {
    scrollCarouselSlots[i] = -1;
    if (titles == NULL || titles->total <= 0)
      continue;
    int index = lunaNavWrap(titles->total, selectedTitleIdx + i - ORBS_LOGO_CACHE_FOCUS);
    if (scrollCarouselPath(getTargetByIdx(titles, index), wanted[i], sizeof(wanted[i])) < 0)
      wanted[i][0] = '\0';
  }
  // Keep texture objects at stable addresses; reuse entries by artwork path,
  // which also distinguishes equal indexes in different filtered libraries.
  for (int i = 0; i < ORBS_LOGO_CACHE_COUNT; i++) {
    if (!wanted[i][0])
      continue;
    for (int slot = 0; slot < ORBS_LOGO_CACHE_COUNT; slot++) {
      if (!strcmp(wanted[i], scrollCarouselCovers[slot].path)) {
        scrollCarouselSlots[i] = slot;
        break;
      }
    }
    if (scrollCarouselSlots[i] >= 0)
      continue;
    for (int slot = 0; slot < ORBS_LOGO_CACHE_COUNT; slot++) {
      int keep = 0;
      for (int j = 0; j < ORBS_LOGO_CACHE_COUNT; j++)
        if (wanted[j][0] && !strcmp(wanted[j], scrollCarouselCovers[slot].path))
          keep = 1;
      if (keep)
        continue;
      releaseGridTexture(&scrollCarouselCovers[slot].texture);
      memset(&scrollCarouselCovers[slot], 0, sizeof(scrollCarouselCovers[slot]));
      snprintf(scrollCarouselCovers[slot].path, sizeof(scrollCarouselCovers[slot].path),
                "%s", wanted[i]);
      scrollCarouselSlots[i] = slot;
      break;
    }
  }
  if (fastScrolling || scrollArtJob.state != 0)
    return;
  static const uint8_t priority[ORBS_LOGO_CACHE_COUNT] = {3, 2, 4, 1, 5, 0, 6};
  for (int p = 0; p < ORBS_LOGO_CACHE_COUNT; p++) {
    int slot = scrollCarouselSlots[priority[p]];
    if (slot < 0 || scrollCarouselCovers[slot].resolved)
      continue;
    if (scrollArtThreadId < 0) {
      scrollCarouselCovers[slot].resolved = 1;
      continue;
    }
    scrollArtJob.kind = SCROLL_JOB_CAROUSEL;
    snprintf(scrollArtJob.path, sizeof(scrollArtJob.path), "%s", scrollCarouselCovers[slot].path);
    scrollArtJob.generation = scrollArtGeneration;
    scrollArtJob.state = 1;
    SignalSema(scrollArtWakeSema);
    break;
  }
}

static void loadOrbsLogo(TargetList *titles, int targetIdx, int cacheIdx) {
  Target *target = getTargetByIdx(titles, targetIdx);
  GSTEXTURE *texture = orbsLogoTextures[cacheIdx];

  releaseGridTexture(texture);
  orbsLogoLoaded[cacheIdx] =
      gameTitleLogoPath(target, artPathBuffer, sizeof(artPathBuffer)) == 0 &&
      loadPNGTextureRGBA(gsGlobal, texture, artPathBuffer) == 0;
  if (orbsLogoLoaded[cacheIdx])
    texture->Filter = GS_FILTER_LINEAR;
  orbsLogoTargets[cacheIdx] = targetIdx;
  orbsLogoResolved[cacheIdx] = 1;
}

GSTEXTURE *getScrollLogoTexture(int cacheIdx) {
  if (cacheIdx < 0 || cacheIdx >= ORBS_LOGO_CACHE_COUNT)
    return NULL;
  int slot = orbsLogoSlots[cacheIdx];
  return orbsLogoLoaded[slot] ? orbsLogoTextures[slot] : NULL;
}

void refreshOrbsLogos(TargetList *titles, int selectedTitleIdx) {
  if (!titles || titles->total <= 0)
    return;
  int wanted[ORBS_LOGO_CACHE_COUNT];
  int reuse[ORBS_LOGO_CACHE_COUNT];
  uint8_t claimed[ORBS_LOGO_CACHE_COUNT] = {0};
  GSTEXTURE *textures[ORBS_LOGO_CACHE_COUNT];
  uint8_t loaded[ORBS_LOGO_CACHE_COUNT];
  uint8_t resolved[ORBS_LOGO_CACHE_COUNT];
  int targets[ORBS_LOGO_CACHE_COUNT];
  // Match the entire incoming window before replacing any outgoing entry.
  // Otherwise a backward step discards the first logo and then every entry
  // still needed by the following slots, while a forward step happens to work.
  for (int i = 0; i < ORBS_LOGO_CACHE_COUNT; i++) {
    // In short lists the window repeats every total positions. Wrap only
    // the draw and request indexes, leaving each texture with one owner.
    if (i < titles->total) {
      orbsLogoSlots[i] = i;
      wanted[i] = lunaNavWrap(titles->total, selectedTitleIdx + i - ORBS_LOGO_CACHE_FOCUS);
    } else {
      orbsLogoSlots[i] = orbsLogoSlots[i - titles->total];
      wanted[i] = -1;
    }
    reuse[i] = -1;
    textures[i] = orbsLogoTextures[i];
    loaded[i] = orbsLogoLoaded[i];
    resolved[i] = orbsLogoResolved[i];
    targets[i] = orbsLogoTargets[i];
    for (int j = 0; j < ORBS_LOGO_CACHE_COUNT; j++) {
      if (!claimed[j] && orbsLogoTargets[j] == wanted[i]) {
        reuse[i] = j;
        claimed[j] = 1;
        break;
      }
    }
  }
  for (int i = 0; i < ORBS_LOGO_CACHE_COUNT; i++) {
    int slot = reuse[i];
    if (slot < 0) {
      for (int j = 0; j < ORBS_LOGO_CACHE_COUNT; j++) {
        if (!claimed[j]) {
          slot = j;
          claimed[j] = 1;
          break;
        }
      }
    }
    orbsLogoTextures[i] = textures[slot];
    orbsLogoLoaded[i] = loaded[slot];
    orbsLogoResolved[i] = resolved[slot];
    orbsLogoTargets[i] = targets[slot];
    if (orbsLogoTargets[i] != wanted[i]) {
      if (wanted[i] >= 0 && scrollArtThreadId < 0) {
        loadOrbsLogo(titles, wanted[i], i);
      } else {
        releaseGridTexture(orbsLogoTextures[i]);
        orbsLogoLoaded[i] = 0;
        orbsLogoResolved[i] = 0;
        orbsLogoTargets[i] = wanted[i];
      }
    }
  }
  if (scrollArtThreadId >= 0 && scrollArtJob.state == 0) {
    static const uint8_t priority[ORBS_LOGO_CACHE_COUNT] = {3, 2, 4, 1, 5, 0, 6};
    for (int p = 0; p < ORBS_LOGO_CACHE_COUNT; p++) {
      int i = orbsLogoSlots[priority[p]];
      if (orbsLogoResolved[i])
        continue;
      int queued = queueScrollArt(getTargetByIdx(titles, orbsLogoTargets[i]), orbsLogoTargets[i]);
      if (queued < 0)
        orbsLogoResolved[i] = 1;
      else
        break;
    }
  }
}

static void scrollArtWorker(void) {
  while (1) {
    WaitSema(scrollArtWakeSema);
    if (scrollArtStopping)
      break;
    GSTEXTURE decoded = {0};
    decoded.Delayed = 1;
    scrollArtJob.result = scrollArtJob.kind == SCROLL_JOB_LOGO
        ? decodePNGTextureRGBA(gsGlobal, &decoded, scrollArtJob.path)
        : decodeCoverPNGTextureRGBA(gsGlobal, &decoded, scrollArtJob.path, NULL);
    if (scrollArtJob.result == 0 && decoded.Mem != NULL &&
        decoded.Width > 0 && decoded.Height > 0 &&
        fitScrollArtToVram(&decoded, scrollArtJob.kind) == 0) {
      decoded.Filter = scrollArtJob.kind == SCROLL_JOB_COVER ? GS_FILTER_NEAREST : GS_FILTER_LINEAR;
      decoded.Delayed = 1;
      decoded.Vram = 0;
      decoded.VramClut = 0;
      scrollArtJob.texture = decoded;
    } else {
      scrollArtJob.result = -1;
      free(decoded.Mem);
      free(decoded.Clut);
    }
    if (scrollArtJob.generation != scrollArtGeneration) {
      free(scrollArtJob.texture.Mem);
      free(scrollArtJob.texture.Clut);
      memset(&scrollArtJob.texture, 0, sizeof(scrollArtJob.texture));
      scrollArtJob.result = -1;
    }
    __asm__ __volatile__("" ::: "memory");
    scrollArtJob.state = 2;
  }
  SignalSema(scrollArtDoneSema);
  ExitThread();
}

static void stopScrollArtWorker(void) {
  if (scrollArtThreadId >= 0) {
    scrollArtStopping = 1;
    SignalSema(scrollArtWakeSema);
    WaitSema(scrollArtDoneSema);
    deleteFinishedWorker(scrollArtThreadId);
    scrollArtThreadId = -1;
  }
  if (scrollArtWakeSema >= 0)
    DeleteSema(scrollArtWakeSema);
  if (scrollArtDoneSema >= 0)
    DeleteSema(scrollArtDoneSema);
  scrollArtWakeSema = scrollArtDoneSema = -1;
  free(scrollArtJob.texture.Mem);
  free(scrollArtJob.texture.Clut);
  memset(&scrollArtJob, 0, sizeof(scrollArtJob));
}

void serviceScrollArt(void) {
  if (scrollArtThreadId < 0 || scrollArtJob.state != 2)
    return;
  __asm__ __volatile__("" ::: "memory");
  if (scrollArtJob.generation == scrollArtGeneration) {
    if (scrollArtJob.kind == SCROLL_JOB_COVER) {
      if (!strcmp(scrollArtJob.path, scrollCoverPath)) {
        releaseGridTexture(&scrollCoverTexture);
        memset(&scrollCoverTexture, 0, sizeof(scrollCoverTexture));
        scrollCoverLoadedPath[0] = '\0';
        if (scrollArtJob.result == 0) {
          scrollCoverTexture = scrollArtJob.texture;
          memset(&scrollArtJob.texture, 0, sizeof(scrollArtJob.texture));
          snprintf(scrollCoverLoadedPath, sizeof(scrollCoverLoadedPath),
                    "%s", scrollArtJob.path);
        }
        scrollCoverResolved = 1;
      }
    } else if (scrollArtJob.kind == SCROLL_JOB_CAROUSEL) {
      for (int i = 0; i < ORBS_LOGO_CACHE_COUNT; i++) {
        if (strcmp(scrollCarouselCovers[i].path, scrollArtJob.path))
          continue;
        releaseGridTexture(&scrollCarouselCovers[i].texture);
        memset(&scrollCarouselCovers[i].texture, 0, sizeof(GSTEXTURE));
        if (scrollArtJob.result == 0) {
          scrollCarouselCovers[i].texture = scrollArtJob.texture;
          memset(&scrollArtJob.texture, 0, sizeof(scrollArtJob.texture));
        }
        scrollCarouselCovers[i].resolved = 1;
        break;
      }
    } else {
      static const uint8_t priority[ORBS_LOGO_CACHE_COUNT] = {3, 2, 4, 1, 5, 0, 6};
      for (int p = 0; p < ORBS_LOGO_CACHE_COUNT; p++) {
        int i = priority[p];
        if (orbsLogoTargets[i] != scrollArtJob.targetIdx || orbsLogoResolved[i])
          continue;
        releaseGridTexture(orbsLogoTextures[i]);
        if (scrollArtJob.result == 0) {
          *orbsLogoTextures[i] = scrollArtJob.texture;
          memset(&scrollArtJob.texture, 0, sizeof(scrollArtJob.texture));
          orbsLogoLoaded[i] = 1;
          // refreshOrbsLogos can evict this result before the frame is drawn.
          // Bind only in drawScrollTexture, after all cache replacements:
          // inline uploads retain the pixel pointer until queue_exec finishes.
        }
        orbsLogoResolved[i] = 1;
        break;
      }
    }
  }
  free(scrollArtJob.texture.Mem);
  free(scrollArtJob.texture.Clut);
  memset(&scrollArtJob, 0, sizeof(scrollArtJob));
}

static int gridArtworkPath(Target *target, char *path, size_t capacity) {
  struct DeviceMapEntry *device;
  if (target == NULL || target->device == NULL || target->id == NULL)
    return -1;
  device = target->device->metadev ? target->device->metadev : target->device;
  if (device->mountpoint == NULL)
    return -1;
  int length = snprintf(path, capacity, "%s/ART/%s_COV.png", device->mountpoint, target->id);
  return length >= 0 && length < (int)capacity ? 0 : -1;
}

static int gridArtworkMissing(const char *path) {
  FILE *file = fopen(path, "rb");
  if (file == NULL) return 1;
  fclose(file);
  return 0;
}

static int findGridThumbnail(const char *path) {
  for (int i = 0; i < CASE_GRID_PAGE_SIZE; i++) {
    if (gridThumbnailCache[i].state && !strcmp(gridThumbnailCache[i].path, path))
      return i;
  }
  return -1;
}

static void rememberGridThumbnail(const char *path, const PSBBNPixel *pixels,
                                   int width, int height) {
  int victim = -1;
  for (int i = 0; i < CASE_GRID_PAGE_SIZE; i++) {
    if (!gridThumbnailCache[i].state) {
      victim = i;
      break;
    }
    if (victim < 0 || gridThumbnailCache[i].lastUsed < gridThumbnailCache[victim].lastUsed)
      victim = i;
  }
  GridThumbnailCacheEntry *entry = &gridThumbnailCache[victim];
  if (pixels != NULL) {
    size_t bytes = (size_t)width * height * sizeof(*pixels);
    PSBBNPixel *resized = realloc(entry->pixels, bytes);
    if (resized == NULL) return;
    entry->pixels = resized;
    memcpy(entry->pixels, pixels, bytes);
  } else {
    free(entry->pixels);
    entry->pixels = NULL;
  }
  snprintf(entry->path, sizeof(entry->path), "%s", path);
  entry->width = width;
  entry->height = height;
  entry->lastUsed = ++gridThumbnailCacheClock;
  entry->state = pixels != NULL ? 1 : 2;
}

static int loadGridCoverArt(Target *target, GSTEXTURE *texture, int thumbnail) {
  releaseGridTexture(texture);
  if (gridArtworkPath(target, artPathBuffer, 255)) return -1;
  if (thumbnail) {
    int cached = findGridThumbnail(artPathBuffer);
    if (cached >= 0) {
      GridThumbnailCacheEntry *entry = &gridThumbnailCache[cached];
      entry->lastUsed = ++gridThumbnailCacheClock;
      if (entry->state == 2)
        return -1;
      size_t bytes = (size_t)entry->width * entry->height * sizeof(PSBBNPixel);
      size_t textureBytes = gsKit_texture_size(entry->width, entry->height, GS_PSM_CT32);
      texture->Mem = memalign(128, textureBytes);
      if (texture->Mem == NULL)
        return -1;
      memset(texture->Mem, 0, textureBytes);
      memcpy(texture->Mem, entry->pixels, bytes);
      texture->Width = entry->width;
      texture->Height = entry->height;
      texture->VramClut = 0;
      texture->Clut = NULL;
      texture->PSM = GS_PSM_CT32;
      texture->Filter = GS_FILTER_LINEAR;
      bindTextureSafe(gsGlobal, texture);
      return 0;
    }
  }
  if (decodeCoverPNGTextureRGBA(gsGlobal, texture, artPathBuffer, NULL)) {
    if (thumbnail) {
      // A missing file stays a placeholder on later visits; other read or
      // decode failures may be retried after the page buffer is replaced.
      if (gridArtworkMissing(artPathBuffer))
        rememberGridThumbnail(artPathBuffer, NULL, 0, 0);
      releaseGridTexture(texture);
    }
    return -1;
  }
  texture->Filter = GS_FILTER_LINEAR;

  if (thumbnail) {
    int width, height;
    caseThumbnailSize(texture->Width, texture->Height, &width, &height);
    PSBBNPixel *pixels = createArtThumbnail((const PSBBNPixel *)texture->Mem,
        texture->Width, texture->Height, width, height);
    if (pixels == NULL) {
      releaseGridTexture(texture);
      return -1;
    }
    free(texture->Mem);
    texture->Mem = (u32 *)pixels;
    texture->Width = width;
    texture->Height = height;
    texture->VramClut = 0;
    texture->Clut = NULL;
    texture->PSM = GS_PSM_CT32;
    texture->Filter = GS_FILTER_LINEAR;
    bindTextureSafe(gsGlobal, texture);
    rememberGridThumbnail(artPathBuffer, pixels, width, height);
  }
  if (!thumbnail) bindTextureSafe(gsGlobal, texture);
  return 0;
}

static void startGridArtWorker(void) {
  gridArtAccepting = 1;
  if (gridArtThreadId >= 0)
    return;
  ee_sema_t semaphore;
  ee_thread_t thread;
  memset(&semaphore, 0, sizeof(semaphore));
  semaphore.max_count = 1;
  gridArtWakeSema = CreateSema(&semaphore);
  gridArtDoneSema = CreateSema(&semaphore);
  if (gridArtWakeSema >= 0 && gridArtDoneSema >= 0) {
    memset(&thread, 0, sizeof(thread));
    thread.func = gridArtWorker;
    thread.stack = gridArtStack;
    thread.stack_size = sizeof(gridArtStack);
    thread.gp_reg = &_gp;
    thread.initial_priority = 0x1f;
    gridArtStopping = 0;
    gridArtThreadId = CreateThread(&thread);
    if (gridArtThreadId >= 0 && StartThread(gridArtThreadId, NULL) >= 0) {
      return;
    }
    if (gridArtThreadId >= 0)
      DeleteThread(gridArtThreadId);
    gridArtThreadId = -1;
  }
  stopGridArtWorker();
  // Retain the synchronous fallback if thread creation failed.
  gridArtAccepting = 1;
}

void pauseGridArtRequests(void) {
  gridArtAccepting = 0;
}

int gridArtIsIdle(void) {
  return gridArtThreadId < 0 || gridArtJob.state != 1;
}

int libraryArtLoading(void) {
  // A decoded result awaiting display no longer competes for storage.
  return classicArtJob.state == 1 || collectionArtJob.state == 1 ||
         collectionFarArtJob.state == 1 || orbitArtJob.state == 1 ||
         scrollArtJob.state == 1 || !gridArtIsIdle();
}

static void gridArtWorker(void) {
  while (1) {
    WaitSema(gridArtWakeSema);
    if (gridArtStopping)
      break;
    GSTEXTURE decoded = {0};
    decoded.Delayed = 1;
    gridArtJob.result = decodeCoverPNGTextureRGBA(gsGlobal, &decoded, gridArtJob.path, NULL);
    if (gridArtJob.result == 0 && decoded.Mem != NULL &&
        decoded.Width > 0 && decoded.Height > 0) {
      if (gridArtJob.slot >= 0) {
        int width, height;
        caseThumbnailSize(decoded.Width, decoded.Height, &width, &height);
        PSBBNPixel *pixels = createArtThumbnail((const PSBBNPixel *)decoded.Mem,
            decoded.Width, decoded.Height, width, height);
        if (pixels == NULL) {
          gridArtJob.result = -1;
        } else {
          free(decoded.Mem);
          decoded.Mem = (u32 *)pixels;
          decoded.Width = width;
          decoded.Height = height;
        }
      }
      if (gridArtJob.result == 0) {
        decoded.PSM = GS_PSM_CT32;
        decoded.Filter = GS_FILTER_LINEAR;
        decoded.Delayed = 1;
        decoded.Vram = 0;
        decoded.VramClut = 0;
        gridArtJob.texture = decoded;
      }
    } else {
      gridArtJob.result = -1;
    }
    if (gridArtJob.result != 0) {
      gridArtJob.missingFile = gridArtworkMissing(gridArtJob.path);
      free(decoded.Mem);
      free(decoded.Clut);
    }
    __asm__ __volatile__("" ::: "memory");
    gridArtJob.state = 2;
  }
  SignalSema(gridArtDoneSema);
  ExitThread();
}

static void stopGridArtWorker(void) {
  gridArtAccepting = 0;
  if (gridArtThreadId >= 0) {
    gridArtStopping = 1;
    SignalSema(gridArtWakeSema);
    WaitSema(gridArtDoneSema);
    deleteFinishedWorker(gridArtThreadId);
    gridArtThreadId = -1;
  }
  if (gridArtWakeSema >= 0)
    DeleteSema(gridArtWakeSema);
  if (gridArtDoneSema >= 0)
    DeleteSema(gridArtDoneSema);
  gridArtWakeSema = gridArtDoneSema = -1;
  free(gridArtJob.texture.Mem);
  free(gridArtJob.texture.Clut);
  memset(&gridArtJob, 0, sizeof(gridArtJob));
}

int serviceGridArt(void) {
  if (gridArtThreadId < 0 || gridArtJob.state != 2)
    return 0;
  __asm__ __volatile__("" ::: "memory");
  if (gridArtJob.slot >= 0) {
    int slot = gridArtJob.slot;
    if (gridArtJob.generation == gridPageGeneration &&
        gridCoverAttempted[slot] && !gridCoverResolved[slot]) {
      if (gridArtJob.result == 0) {
        GSTEXTURE *texture = gridCoverTextures[slot];
        releaseGridTexture(texture);
        *texture = gridArtJob.texture;
        memset(&gridArtJob.texture, 0, sizeof(gridArtJob.texture));
        gridCoverLoaded[slot] = 1;
        rememberGridThumbnail(gridArtJob.path, (const PSBBNPixel *)texture->Mem,
                              texture->Width, texture->Height);
        // Refresh can evict these pixels before drawing. Inline uploads retain
        // Mem until queue_exec, so bind only in the renderer after replacements.
      } else if (gridArtJob.missingFile) {
        rememberGridThumbnail(gridArtJob.path, NULL, 0, 0);
      }
      gridCoverResolved[slot] = 1;
    }
  } else {
    if (gridArtJob.generation == gridSelectedGeneration &&
        gridSelectedStatus == 1 &&
        strcmp(gridSelectedPath, gridArtJob.path) == 0) {
      GSTEXTURE *texture = gridSelectedTexture;
      releaseGridTexture(texture);
      snprintf(gridSelectedPath, sizeof(gridSelectedPath),
               "%s", gridArtJob.path);
      if (gridArtJob.result == 0) {
        *texture = gridArtJob.texture;
        memset(&gridArtJob.texture, 0, sizeof(gridArtJob.texture));
        gridSelectedLoaded = 1;
        gridSelectedStatus = 2;
        // Upload while drawing, after the page/selection cache is refreshed.
      } else {
        gridSelectedStatus = 3;
      }
    }
  }
  free(gridArtJob.texture.Mem);
  free(gridArtJob.texture.Clut);
  memset(&gridArtJob, 0, sizeof(gridArtJob));
  return 1;
}

void resetGridPage(void) {
  gridPageGeneration++;
  for (int slot = 0; slot < CASE_GRID_PAGE_SIZE; slot++) {
    releaseGridTexture(gridCoverTextures[slot]);
    gridCoverLoaded[slot] = 0;
    gridCoverAttempted[slot] = 0;
    gridCoverResolved[slot] = 0;
  }
}

void releaseGridCovers(void) {
  // Finish decoding before freeing the page and preview.
  stopGridArtWorker();
  resetGridPage();
  releaseGridTexture(gridSelectedTexture);
}

void resetGridArt(void) {
  // A case style change can reuse the same cached thumbnails.
  releaseGridCovers();
  startGridArtWorker();
}

void closeGridArt(void) {
  releaseGridCovers();
  clearGridThumbnails();
}

int gridPageSlotReady(int slot) {
  return slot >= 0 && slot < CASE_GRID_PAGE_SIZE && gridCoverResolved[slot];
}

// Queue one requested tile first, then resume the remaining slots in order.
// A missing PNG still resolves its slot so the page can show a placeholder.
int loadGridPageStep(TargetList *titles, int pageBase, int *nextSlot, int prioritySlot) {
  const int pageSize = CASE_GRID_PAGE_SIZE;
  if (!gridArtAccepting) {
    for (int slot = 0; slot < pageSize; slot++) {
      if (!gridCoverResolved[slot])
        return 0;
    }
    return 1;
  }
  if (gridArtThreadId >= 0) {
    while (1) {
      int slot = prioritySlot >= 0 && prioritySlot < pageSize &&
                 !gridCoverAttempted[prioritySlot]
          ? prioritySlot : -1;
      if (slot < 0) {
        while (*nextSlot < pageSize && gridCoverAttempted[*nextSlot])
          (*nextSlot)++;
        if (*nextSlot >= pageSize)
          break;
        slot = *nextSlot;
      }
      int targetIdx = pageBase + slot;
      if (targetIdx >= titles->total) {
        gridCoverAttempted[slot] = 1;
        gridCoverResolved[slot] = 1;
        continue;
      }
      Target *target = getTargetByIdx(titles, targetIdx);
      char path[255];
      if (gridArtworkPath(target, path, sizeof(path)) < 0) {
        gridCoverAttempted[slot] = 1;
        gridCoverResolved[slot] = 1;
        continue;
      }
      if (findGridThumbnail(path) >= 0) {
        gridCoverLoaded[slot] =
            loadGridCoverArt(target, gridCoverTextures[slot], 1) == 0;
        gridCoverAttempted[slot] = 1;
        gridCoverResolved[slot] = 1;
      } else if (gridArtJob.state == 0) {
        gridArtJob.slot = slot;
        gridArtJob.generation = gridPageGeneration;
        snprintf(gridArtJob.path, sizeof(gridArtJob.path), "%s", path);
        gridArtJob.state = 1;
        gridCoverAttempted[slot] = 1;
        SignalSema(gridArtWakeSema);
      }
      break;
    }
    for (int slot = 0; slot < pageSize; slot++) {
      if (!gridCoverResolved[slot])
        return 0;
    }
    return 1;
  }
  if (prioritySlot >= 0 && prioritySlot < pageSize &&
      !gridCoverAttempted[prioritySlot]) {
    int targetIdx = pageBase + prioritySlot;
    gridCoverAttempted[prioritySlot] = 1;
    gridCoverResolved[prioritySlot] = 1;
    if (targetIdx < titles->total) {
      Target *target = getTargetByIdx(titles, targetIdx);
      gridCoverLoaded[prioritySlot] =
          (loadGridCoverArt(target, gridCoverTextures[prioritySlot], 1) == 0);
    }
    return 0;
  }
  while (*nextSlot < pageSize) {
    int slot = (*nextSlot)++;
    int targetIdx = pageBase + slot;

    if (gridCoverAttempted[slot])
      continue;
    gridCoverAttempted[slot] = 1;
    gridCoverResolved[slot] = 1;

    if (targetIdx < titles->total) {
      Target *target = getTargetByIdx(titles, targetIdx);
      gridCoverLoaded[slot] =
          (loadGridCoverArt(target, gridCoverTextures[slot], 1) == 0);
      break;
    }
  }
  return *nextSlot >= pageSize;
}

int refreshGridSelectedCover(Target *target) {
  if (!gridArtAccepting)
    return gridSelectedStatus == 2 ? 1 : gridSelectedStatus == 3 ? 0 : -1;
  if (gridArtThreadId >= 0) {
    char path[255];
    int pathResult = gridArtworkPath(target, path, sizeof(path));
    if (pathResult < 0)
      return 0;
    if (strcmp(gridSelectedPath, path) != 0) {
      releaseGridTexture(gridSelectedTexture);
      snprintf(gridSelectedPath, sizeof(gridSelectedPath), "%s", path);
    }
    if (gridSelectedStatus == 2)
      return 1;
    if (gridSelectedStatus == 3)
      return 0;
    if (gridSelectedStatus == 1 || gridArtJob.state != 0)
      return -1;
    gridArtJob.slot = -1;
    gridArtJob.generation = gridSelectedGeneration;
    snprintf(gridArtJob.path, sizeof(gridArtJob.path), "%s", path);
    gridArtJob.state = 1;
    gridSelectedStatus = 1;
    SignalSema(gridArtWakeSema);
    return -1;
  }
  gridSelectedLoaded = (loadGridCoverArt(target, gridSelectedTexture, 0) == 0);
  return gridSelectedLoaded;
}

static void loadPSBBNCoverCacheEntry(TargetList *titles, int selectedTitleIdx, int cacheIdx,
                                     int useFullResolution) {
  int targetIdx = lunaNavWrap(titles->total, selectedTitleIdx + cacheIdx - PSBBN_COVER_CACHE_FOCUS);
  Target *target = getTargetByIdx(titles, targetIdx);
  psbbnCoverLoaded[cacheIdx] = (loadPSBBNCoverArt(target->device, target->id, cacheIdx,
                                                  useFullResolution &&
                                                      (cacheIdx == PSBBN_COVER_CACHE_FOCUS ||
                                                       cacheIdx == PSBBN_COVER_CACHE_FOCUS - 1)) == 0);
}

void refreshPSBBNCovers(TargetList *titles, int selectedTitleIdx, int previousTitleIdx,
                        int useFullResolution) {
  int direction = lunaNavDirection(titles->total, previousTitleIdx, selectedTitleIdx);

  if (previousTitleIdx >= 0 && direction > 0 && lunaNavWrap(titles->total, previousTitleIdx + 1) == selectedTitleIdx) {
    char recycledKey[255];
    strcpy(recycledKey, collectionCoverKeys[0]);
    GSTEXTURE *recycledTexture = psbbnCoverTextures[0];
    void *recycledSource = psbbnCoverSourcePixels[0];
    void *recycledThumbnail = collectionCoverThumbnailPixels[0];
    void *recycledPreview = collectionCoverPreviewPixels[0];
    int recycledWidth = psbbnCoverSourceWidth[0];
    int recycledHeight = psbbnCoverSourceHeight[0];
    uint8_t recycledLevel = collectionCoverResidentLevel[0];
    for (int cacheIdx = 0; cacheIdx < PSBBN_COVER_CACHE_COUNT - 1; cacheIdx++) {
      psbbnCoverTextures[cacheIdx] = psbbnCoverTextures[cacheIdx + 1];
      psbbnCoverLoaded[cacheIdx] = psbbnCoverLoaded[cacheIdx + 1];
      psbbnCoverSourcePixels[cacheIdx] = psbbnCoverSourcePixels[cacheIdx + 1];
      collectionCoverThumbnailPixels[cacheIdx] = collectionCoverThumbnailPixels[cacheIdx + 1];
      collectionCoverPreviewPixels[cacheIdx] = collectionCoverPreviewPixels[cacheIdx + 1];
      psbbnCoverSourceWidth[cacheIdx] = psbbnCoverSourceWidth[cacheIdx + 1];
      psbbnCoverSourceHeight[cacheIdx] = psbbnCoverSourceHeight[cacheIdx + 1];
      collectionCoverResidentLevel[cacheIdx] = collectionCoverResidentLevel[cacheIdx + 1];
      strcpy(collectionCoverKeys[cacheIdx], collectionCoverKeys[cacheIdx + 1]);
    }
    psbbnCoverTextures[PSBBN_COVER_CACHE_COUNT - 1] = recycledTexture;
    psbbnCoverSourcePixels[PSBBN_COVER_CACHE_COUNT - 1] = recycledSource;
    collectionCoverThumbnailPixels[PSBBN_COVER_CACHE_COUNT - 1] = recycledThumbnail;
    collectionCoverPreviewPixels[PSBBN_COVER_CACHE_COUNT - 1] = recycledPreview;
    psbbnCoverSourceWidth[PSBBN_COVER_CACHE_COUNT - 1] = recycledWidth;
    psbbnCoverSourceHeight[PSBBN_COVER_CACHE_COUNT - 1] = recycledHeight;
    collectionCoverResidentLevel[PSBBN_COVER_CACHE_COUNT - 1] = recycledLevel;
    strcpy(collectionCoverKeys[PSBBN_COVER_CACHE_COUNT - 1], recycledKey);
    releasePSBBNCoverCacheEntry(PSBBN_COVER_CACHE_COUNT - 1);
    loadPSBBNCoverCacheEntry(titles, selectedTitleIdx, PSBBN_COVER_CACHE_COUNT - 1,
                            useFullResolution);
    return;
  }

  if (previousTitleIdx >= 0 && direction < 0 && lunaNavWrap(titles->total, previousTitleIdx - 1) == selectedTitleIdx) {
    char recycledKey[255];
    strcpy(recycledKey, collectionCoverKeys[PSBBN_COVER_CACHE_COUNT - 1]);
    GSTEXTURE *recycledTexture = psbbnCoverTextures[PSBBN_COVER_CACHE_COUNT - 1];
    void *recycledSource = psbbnCoverSourcePixels[PSBBN_COVER_CACHE_COUNT - 1];
    void *recycledThumbnail = collectionCoverThumbnailPixels[PSBBN_COVER_CACHE_COUNT - 1];
    void *recycledPreview = collectionCoverPreviewPixels[PSBBN_COVER_CACHE_COUNT - 1];
    int recycledWidth = psbbnCoverSourceWidth[PSBBN_COVER_CACHE_COUNT - 1];
    int recycledHeight = psbbnCoverSourceHeight[PSBBN_COVER_CACHE_COUNT - 1];
    uint8_t recycledLevel = collectionCoverResidentLevel[PSBBN_COVER_CACHE_COUNT - 1];
    for (int cacheIdx = PSBBN_COVER_CACHE_COUNT - 1; cacheIdx > 0; cacheIdx--) {
      psbbnCoverTextures[cacheIdx] = psbbnCoverTextures[cacheIdx - 1];
      psbbnCoverLoaded[cacheIdx] = psbbnCoverLoaded[cacheIdx - 1];
      psbbnCoverSourcePixels[cacheIdx] = psbbnCoverSourcePixels[cacheIdx - 1];
      collectionCoverThumbnailPixels[cacheIdx] = collectionCoverThumbnailPixels[cacheIdx - 1];
      collectionCoverPreviewPixels[cacheIdx] = collectionCoverPreviewPixels[cacheIdx - 1];
      psbbnCoverSourceWidth[cacheIdx] = psbbnCoverSourceWidth[cacheIdx - 1];
      psbbnCoverSourceHeight[cacheIdx] = psbbnCoverSourceHeight[cacheIdx - 1];
      collectionCoverResidentLevel[cacheIdx] = collectionCoverResidentLevel[cacheIdx - 1];
      strcpy(collectionCoverKeys[cacheIdx], collectionCoverKeys[cacheIdx - 1]);
    }
    psbbnCoverTextures[0] = recycledTexture;
    psbbnCoverSourcePixels[0] = recycledSource;
    collectionCoverThumbnailPixels[0] = recycledThumbnail;
    collectionCoverPreviewPixels[0] = recycledPreview;
    psbbnCoverSourceWidth[0] = recycledWidth;
    psbbnCoverSourceHeight[0] = recycledHeight;
    collectionCoverResidentLevel[0] = recycledLevel;
    strcpy(collectionCoverKeys[0], recycledKey);
    releasePSBBNCoverCacheEntry(0);
    loadPSBBNCoverCacheEntry(titles, selectedTitleIdx, 0, useFullResolution);
    return;
  }

  releasePSBBNCovers();
  for (int cacheIdx = 0; cacheIdx < PSBBN_COVER_CACHE_COUNT; cacheIdx++)
    loadPSBBNCoverCacheEntry(titles, selectedTitleIdx, cacheIdx, useFullResolution);
}

static void refreshBackgroundCovers(TargetList *titles, int selectedTitleIdx,
                                    int previousTitleIdx) {
  missingFocusSince = 0;
  int direction = lunaNavDirection(titles->total, previousTitleIdx, selectedTitleIdx);
  if (previousTitleIdx >= 0 && direction > 0 &&
      lunaNavWrap(titles->total, previousTitleIdx + 1) == selectedTitleIdx) {
    char recycledKey[255];
    strcpy(recycledKey, collectionCoverKeys[0]);
    GSTEXTURE *recycled = psbbnCoverTextures[0];
    void *recycledSource = psbbnCoverSourcePixels[0];
    void *recycledThumbnail = collectionCoverThumbnailPixels[0];
    void *recycledPreview = collectionCoverPreviewPixels[0];
    int recycledWidth = psbbnCoverSourceWidth[0];
    int recycledHeight = psbbnCoverSourceHeight[0];
    uint8_t recycledLevel = collectionCoverResidentLevel[0];
    uint8_t recycledResolved = collectionCoverResolved[0];
    for (int i = 0; i < PSBBN_COVER_CACHE_COUNT - 1; i++) {
      psbbnCoverTextures[i] = psbbnCoverTextures[i + 1];
      psbbnCoverLoaded[i] = psbbnCoverLoaded[i + 1];
      collectionCoverAttempted[i] = collectionCoverAttempted[i + 1];
      collectionCoverResolved[i] = collectionCoverResolved[i + 1];
      psbbnCoverSourcePixels[i] = psbbnCoverSourcePixels[i + 1];
      collectionCoverThumbnailPixels[i] = collectionCoverThumbnailPixels[i + 1];
      collectionCoverPreviewPixels[i] = collectionCoverPreviewPixels[i + 1];
      psbbnCoverSourceWidth[i] = psbbnCoverSourceWidth[i + 1];
      psbbnCoverSourceHeight[i] = psbbnCoverSourceHeight[i + 1];
      collectionCoverResidentLevel[i] = collectionCoverResidentLevel[i + 1];
      strcpy(collectionCoverKeys[i], collectionCoverKeys[i + 1]);
    }
    psbbnCoverTextures[PSBBN_COVER_CACHE_COUNT - 1] = recycled;
    psbbnCoverSourcePixels[PSBBN_COVER_CACHE_COUNT - 1] = recycledSource;
    collectionCoverThumbnailPixels[PSBBN_COVER_CACHE_COUNT - 1] = recycledThumbnail;
    collectionCoverPreviewPixels[PSBBN_COVER_CACHE_COUNT - 1] = recycledPreview;
    psbbnCoverSourceWidth[PSBBN_COVER_CACHE_COUNT - 1] = recycledWidth;
    psbbnCoverSourceHeight[PSBBN_COVER_CACHE_COUNT - 1] = recycledHeight;
    collectionCoverResidentLevel[PSBBN_COVER_CACHE_COUNT - 1] = recycledLevel;
    collectionCoverResolved[PSBBN_COVER_CACHE_COUNT - 1] = recycledResolved;
    strcpy(collectionCoverKeys[PSBBN_COVER_CACHE_COUNT - 1], recycledKey);
    releasePSBBNCoverCacheEntry(PSBBN_COVER_CACHE_COUNT - 1);
  } else if (previousTitleIdx >= 0 && direction < 0 &&
             lunaNavWrap(titles->total, previousTitleIdx - 1) == selectedTitleIdx) {
    char recycledKey[255];
    strcpy(recycledKey, collectionCoverKeys[PSBBN_COVER_CACHE_COUNT - 1]);
    GSTEXTURE *recycled = psbbnCoverTextures[PSBBN_COVER_CACHE_COUNT - 1];
    void *recycledSource = psbbnCoverSourcePixels[PSBBN_COVER_CACHE_COUNT - 1];
    void *recycledThumbnail = collectionCoverThumbnailPixels[PSBBN_COVER_CACHE_COUNT - 1];
    void *recycledPreview = collectionCoverPreviewPixels[PSBBN_COVER_CACHE_COUNT - 1];
    int recycledWidth = psbbnCoverSourceWidth[PSBBN_COVER_CACHE_COUNT - 1];
    int recycledHeight = psbbnCoverSourceHeight[PSBBN_COVER_CACHE_COUNT - 1];
    uint8_t recycledLevel = collectionCoverResidentLevel[PSBBN_COVER_CACHE_COUNT - 1];
    uint8_t recycledResolved = collectionCoverResolved[PSBBN_COVER_CACHE_COUNT - 1];
    for (int i = PSBBN_COVER_CACHE_COUNT - 1; i > 0; i--) {
      psbbnCoverTextures[i] = psbbnCoverTextures[i - 1];
      psbbnCoverLoaded[i] = psbbnCoverLoaded[i - 1];
      collectionCoverAttempted[i] = collectionCoverAttempted[i - 1];
      collectionCoverResolved[i] = collectionCoverResolved[i - 1];
      psbbnCoverSourcePixels[i] = psbbnCoverSourcePixels[i - 1];
      collectionCoverThumbnailPixels[i] = collectionCoverThumbnailPixels[i - 1];
      collectionCoverPreviewPixels[i] = collectionCoverPreviewPixels[i - 1];
      psbbnCoverSourceWidth[i] = psbbnCoverSourceWidth[i - 1];
      psbbnCoverSourceHeight[i] = psbbnCoverSourceHeight[i - 1];
      collectionCoverResidentLevel[i] = collectionCoverResidentLevel[i - 1];
      strcpy(collectionCoverKeys[i], collectionCoverKeys[i - 1]);
    }
    psbbnCoverTextures[0] = recycled;
    psbbnCoverSourcePixels[0] = recycledSource;
    collectionCoverThumbnailPixels[0] = recycledThumbnail;
    collectionCoverPreviewPixels[0] = recycledPreview;
    psbbnCoverSourceWidth[0] = recycledWidth;
    psbbnCoverSourceHeight[0] = recycledHeight;
    collectionCoverResidentLevel[0] = recycledLevel;
    collectionCoverResolved[0] = recycledResolved;
    strcpy(collectionCoverKeys[0], recycledKey);
    releasePSBBNCoverCacheEntry(0);
  } else {
    releasePSBBNCovers();
  }
}

static void restoreCollectionCoverPixels(int cacheIdx, const char *path,
                                         CollectionArtPixels *pixels) {
  GSTEXTURE *texture = psbbnCoverTextures[cacheIdx];
  memset(texture, 0, sizeof(*texture));
  texture->Mem = pixels->thumbnail;
  texture->Width = texture->Height = PSBBN_THUMBNAIL_SIZE;
  texture->PSM = GS_PSM_CT32;
  texture->Filter = GS_FILTER_LINEAR;
  texture->Delayed = 1;
  psbbnCoverSourcePixels[cacheIdx] = pixels->source;
  collectionCoverPreviewPixels[cacheIdx] = pixels->preview;
  collectionCoverThumbnailPixels[cacheIdx] = pixels->thumbnail;
  psbbnCoverSourceWidth[cacheIdx] = pixels->width;
  psbbnCoverSourceHeight[cacheIdx] = pixels->height;
  strcpy(collectionCoverKeys[cacheIdx], path);
  psbbnCoverLoaded[cacheIdx] = collectionCoverAttempted[cacheIdx] = collectionCoverResolved[cacheIdx] = 1;
  memset(pixels, 0, sizeof(*pixels));
}

// An active slot can lend its pixels without transferring its texture or VRAM.
// History owns a bundle exclusively until the first slot takes it back.
static int reuseCollectionCover(int cacheIdx, const char *path) {
  CollectionArtPixels pixels;
  int active = activeCollectionCover(path);
  if (active == cacheIdx) {
    collectionCoverAttempted[cacheIdx] = collectionCoverResolved[cacheIdx] = 1;
    return 1;
  }
  if (active >= 0)
    pixels = collectionSlotPixels(active);
  else if (!collectionArtReuseTake(&collectionReuseCache, path, &pixels))
    return 0;
  releasePSBBNCoverCacheEntry(cacheIdx);
  restoreCollectionCoverPixels(cacheIdx, path, &pixels);
  return 1;
}

static void restoreAvailableCollectionCovers(TargetList *titles, int selectedTitleIdx,
                                              const uint8_t *priority) {
  char path[COLLECTION_ART_PATH];
  for (int p = 0; p < PSBBN_COVER_CACHE_COUNT; p++) {
    int i = priority[p];
    if (!collectionCoverResolved[i] &&
        collectionCoverPath(titles, selectedTitleIdx, i, path, sizeof(path)) == 0)
      reuseCollectionCover(i, path);
  }
}

int getCollectionCoverSourceSize(int cacheIdx,int *width,int *height) {
  if(cacheIdx<0 || cacheIdx>=PSBBN_COVER_CACHE_COUNT || !width || !height ||
     psbbnCoverSourceWidth[cacheIdx]<=0 || psbbnCoverSourceHeight[cacheIdx]<=0)return 0;
  *width=psbbnCoverSourceWidth[cacheIdx];*height=psbbnCoverSourceHeight[cacheIdx];return 1;
}

void setGenreCoverArt(int enabled) {
  enabled=enabled!=0;
  if(genreCoverArt==enabled)return;
  // Jobs capture their path; invalidating the generation prevents stale art.
  releasePSBBNCovers();
  genreCoverArt=enabled;
}

void refreshCollectionCovers(TargetList *titles, int selectedTitleIdx, int previousTitleIdx) {
  collectionNavigationDirection = previousTitleIdx >= 0 ?
      lunaNavDirection(titles->total, previousTitleIdx, selectedTitleIdx) : 0;
  planCollectionPrefetch(titles, selectedTitleIdx, collectionNavigationDirection);
  CollectionArtPixels incoming = {0};
  char incomingPath[COLLECTION_ART_PATH];
  int incomingSlot = collectionNavigationDirection > 0 ? PSBBN_COVER_CACHE_COUNT - 1 : 0;
  // Transfer a prepared incoming cover before retaining the outgoing one.
  // Otherwise a full pool evicts useful pixels for a temporary extra entry.
  int adjacent = previousTitleIdx >= 0 && collectionNavigationDirection != 0 &&
      lunaNavWrap(titles->total, previousTitleIdx + collectionNavigationDirection) == selectedTitleIdx;
  int restored = adjacent && collectionCoverPath(titles, selectedTitleIdx, incomingSlot,
                                                  incomingPath, sizeof(incomingPath)) == 0 &&
      collectionArtReuseTake(&collectionReuseCache, incomingPath, &incoming);
  refreshBackgroundCovers(titles, selectedTitleIdx, previousTitleIdx);
  if (restored)
    restoreCollectionCoverPixels(incomingSlot, incomingPath, &incoming);
  cancelObsoleteCollectionArtJob(&collectionArtJob, titles, selectedTitleIdx);
  cancelObsoleteCollectionArtJob(&collectionFarArtJob, titles, selectedTitleIdx);
}

static void swapCollectionCoverSlots(int first, int second) {
  // The texture object keeps its GS allocation when its slot changes.
#define SWAP_SLOT(slots) do { \
  __typeof__((slots)[0]) saved; \
  memcpy(&saved, &(slots)[first], sizeof(saved)); \
  memcpy(&(slots)[first], &(slots)[second], sizeof(saved)); \
  memcpy(&(slots)[second], &saved, sizeof(saved)); \
} while (0)
  SWAP_SLOT(psbbnCoverTextures);
  SWAP_SLOT(psbbnCoverLoaded);
  SWAP_SLOT(psbbnCoverSourcePixels);
  SWAP_SLOT(psbbnCoverSourceWidth);
  SWAP_SLOT(psbbnCoverSourceHeight);
  SWAP_SLOT(collectionCoverThumbnailPixels);
  SWAP_SLOT(collectionCoverPreviewPixels);
  SWAP_SLOT(collectionCoverResidentLevel);
  SWAP_SLOT(collectionCoverKeys);
  SWAP_SLOT(collectionCoverAttempted);
  SWAP_SLOT(collectionCoverResolved);
#undef SWAP_SLOT
}

void remapCollectionCovers(TargetList *titles, int selectedTitleIdx) {
  missingFocusSince = 0;
  collectionNavigationDirection = 0;
  collectionPrefetchTitles = NULL; // The filter edits the list in place.
  if (titles->total == 0) {
    releasePSBBNCovers();
    return;
  }

  releaseCollectionCornerArt();
  planCollectionPrefetch(titles, selectedTitleIdx, 0);
  uint8_t priority[PSBBN_COVER_CACHE_COUNT];
  uint8_t retained[PSBBN_COVER_CACHE_COUNT] = {0};
  char paths[PSBBN_COVER_CACHE_COUNT][COLLECTION_ART_PATH];
  CollectionArtPixels cached[PSBBN_COVER_CACHE_COUNT] = {0};
  collectionArtPriority(priority, 0, 0, 0);

  // Match by artwork path because the same slots now refer to a different list.
  for (int p = 0; p < PSBBN_COVER_CACHE_COUNT; p++) {
    int slot = priority[p];
    char *path = paths[slot];
    if (collectionCoverPath(titles, selectedTitleIdx, slot, path, sizeof(paths[slot])) < 0) {
      path[0] = '\0';
      continue;
    }
    for (int offset = 0; offset < PSBBN_COVER_CACHE_COUNT; offset++) {
      int candidate = (slot + offset) % PSBBN_COVER_CACHE_COUNT;
      if (retained[candidate] || !psbbnCoverLoaded[candidate] ||
          strcmp(collectionCoverKeys[candidate], path) != 0)
        continue;
      if (candidate != slot)
        swapCollectionCoverSlots(slot, candidate);
      retained[slot] = 1;
      break;
    }
    if (!retained[slot])
      collectionArtReuseTake(&collectionReuseCache, path, &cached[slot]);
  }

  // Take incoming history before storing outgoing pixels under the same budget.
  for (int p = PSBBN_COVER_CACHE_COUNT - 1; p >= 0; p--) {
    int slot = priority[p];
    if (retained[slot])
      continue;
    releasePSBBNCoverCacheEntry(slot);
    if (cached[slot].source != NULL)
      restoreCollectionCoverPixels(slot, paths[slot], &cached[slot]);
    else if (paths[slot][0] == '\0')
      collectionCoverAttempted[slot] = collectionCoverResolved[slot] = 1;
  }

  // The workers own paths, so matching in-flight jobs can still be adopted.
  cancelObsoleteCollectionArtJob(&collectionArtJob, titles, selectedTitleIdx);
  cancelObsoleteCollectionArtJob(&collectionFarArtJob, titles, selectedTitleIdx);
}

void refreshOrbitCovers(TargetList *titles, int selectedTitleIdx, int previousTitleIdx) {
  if (previousTitleIdx >= 0 && titles->total > 0) {
    int direction = lunaNavDirection(titles->total, previousTitleIdx, selectedTitleIdx);
    if (lunaNavWrap(titles->total, previousTitleIdx + direction) == selectedTitleIdx)
      captureOrbitOutgoing(direction > 0 ? 0 : PSBBN_COVER_CACHE_COUNT - 1);
  }
  if (orbitArtThreadId < 0) {
    refreshPSBBNCovers(titles, selectedTitleIdx, previousTitleIdx, 1);
    return;
  }
  refreshBackgroundCovers(titles, selectedTitleIdx, previousTitleIdx);
}

typedef enum { COVER_REQUEST, COVER_PREFETCH, COVER_RETRY } CoverRequestKind;

static void queueCoverJob(PSBBNArtJob *job, const char *path, uint32_t generation,
                          int wakeSema, CoverRequestKind kind) {
  snprintf(job->path, sizeof(job->path), "%s", path);
  job->generation = generation;
  job->result = -1;
  job->cancelled = 0;
  job->prefetch = kind == COVER_PREFETCH;
  job->retry = kind == COVER_RETRY;
  job->genreCover = genreCoverArt;
  job->sourceWidth = job->sourceHeight = 0;
  job->state = 1;
  SignalSema(wakeSema);
}

static void retryMissingFocus(TargetList *titles, int selectedTitleIdx, int settled,
                              PSBBNArtJob *job, uint32_t generation, int wakeSema) {
  if (!settled || genreCoverArt ||
      collectionCoverResolved[PSBBN_COVER_CACHE_FOCUS] != COVER_MISSING_RETRYABLE) {
    missingFocusSince = 0;
    return;
  }
  uint32_t now = uiNowMs();
  if (!missingFocusSince) missingFocusSince = now;
  // Let first requests finish and avoid competing with navigation.
  if ((uint32_t)(now - missingFocusSince) < 600 || job->state != 0 ||
      (job == &collectionArtJob && collectionFarArtJob.state != 0))
    return;

  char path[255], other[255];
  if (collectionCoverPath(titles, selectedTitleIdx, PSBBN_COVER_CACHE_FOCUS,
                          path, sizeof(path)) < 0)
    return;
  // Wrapped lists can show the same file in several slots. Spend one retry
  // per cached path, even if the file is genuinely absent.
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++)
    if (collectionCoverResolved[i] == COVER_MISSING_RETRYABLE &&
        collectionCoverPath(titles, selectedTitleIdx, i, other, sizeof(other)) == 0 &&
        !strcmp(path, other))
      collectionCoverResolved[i] = COVER_RESOLVED;
  missingFocusSince = 0;
  queueCoverJob(job, path, generation, wakeSema, COVER_RETRY);
}

static void serviceBackgroundCovers(TargetList *titles, int selectedTitleIdx,
                                    PSBBNArtJob *job, uint32_t generation,
                                    int wakeSema, const uint8_t *priority,
                                    const PSBBNArtJob *otherJob, int allowRequests,
                                    int requestCount) {
  char path[255];
  if (job->state == 2) {
    __asm__ __volatile__("" ::: "memory");

    if (job->cancelled) {
      if (job->prefetch) collectionArtPrefetchAttempt(&collectionReuseCache, job->path, 0);
      // A reversal can make this path useful again before cancellation finishes.
      // Retry it instead of treating the cancelled request as missing artwork.
      for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
        if (!collectionCoverResolved[i] &&
            collectionCoverPath(titles, selectedTitleIdx, i, path, sizeof(path)) == 0 &&
            strcmp(path, job->path) == 0)
          collectionCoverAttempted[i] = 0;
      }
    } else if (job->generation == generation) {
      // A wrapped list can request the same path at several positions. Resolve
      // them together before either worker can schedule another copy.
      for (int p = 0; p < PSBBN_COVER_CACHE_COUNT; p++) {
        int i = priority[p];
        // A successful retry can replace an already displayed fallback.
        if ((collectionCoverResolved[i] && (!job->retry || psbbnCoverLoaded[i] || job->result != 0)) ||
            collectionCoverPath(titles, selectedTitleIdx, i, path, sizeof(path)) < 0 ||
            strcmp(path, job->path) != 0)
          continue;
        if (reuseCollectionCover(i, job->path))
          continue;
        if (job->result != 0) {
          collectionCoverAttempted[i] = 1;
          collectionCoverResolved[i] = job->genreCover || job->retry
              ? COVER_RESOLVED : COVER_MISSING_RETRYABLE;
          continue;
        }
        CollectionArtPixels pixels = {job->sourcePixels, job->previewPixels,
            job->texture.Mem, job->sourceWidth, job->sourceHeight, 0};
        job->sourcePixels = job->previewPixels = job->texture.Mem = NULL;
        releasePSBBNCoverCacheEntry(i);
        restoreCollectionCoverPixels(i, job->path, &pixels);
      }
    }

    // A successful decode that left the window is still useful on a reversal
    // or list switch. Retain its complete artwork without touching worker memory.
    if (job->sourcePixels != NULL && !job->cancelled && activeCollectionCover(job->path) < 0 &&
        (!job->prefetch || job->generation == generation)) {
      CollectionArtPixels pixels = {job->sourcePixels, job->previewPixels, job->texture.Mem,
          job->sourceWidth, job->sourceHeight,
          (size_t)gsKit_texture_size(job->sourceWidth, job->sourceHeight, GS_PSM_CT32) +
          (PSBBN_PREVIEW_SIZE * PSBBN_PREVIEW_SIZE +
           PSBBN_THUMBNAIL_SIZE * PSBBN_THUMBNAIL_SIZE) * sizeof(PSBBNPixel)};
      if (collectionArtReusePut(&collectionReuseCache, job->path, &pixels)) {
        job->sourcePixels = job->previewPixels = job->texture.Mem = NULL;
      } else if (job->prefetch && collectionReuseCache.forward &&
                 collectionArtReuseRank(&collectionReuseCache, job->path) >= 0) {
        // The cache remembers this path's actual size, including a rejected
        // bundle, so reordering demand cannot repeatedly decode it to test fit.
        collectionArtPrefetchAttempt(&collectionReuseCache, job->path, 0);
      }
    }
    clearPSBBNArtJob(job);
  }
  if (!allowRequests || job->state != 0)
    return;
  for (int p = 0; p < requestCount; p++) {
    int i = priority[p];
    if (collectionCoverAttempted[i] ||
        collectionCoverPath(titles, selectedTitleIdx, i, path, sizeof(path)) < 0)
      continue;
    if (otherJob != NULL && otherJob->state != 0 &&
        strcmp(path, otherJob->path) == 0)
      continue;
    // A late completion can enter history after this frame's restore pass.
    // Leave it there for the next pass instead of decoding it again.
    if (collectionReuseCache.bytes && collectionArtReuseContains(&collectionReuseCache, path))
      continue;
    collectionCoverAttempted[i] = 1;
    queueCoverJob(job, path, generation, wakeSema, COVER_REQUEST);
    break;
  }
}

static void serviceCollectionForwardPrefetch(TargetList *titles, int selectedTitleIdx,
                                             int entering) {
  if (!collectionArtForeground || !collectionReuseCache.forward || entering ||
      collectionArtJob.state != 0 || collectionFarArtJob.state != 0)
    return;
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++)
    if (!collectionCoverResolved[i]) return;
  PSBBNArtJob *job = collectionFarArtThreadId >= 0 ? &collectionFarArtJob : &collectionArtJob;
  int wakeSema = collectionFarArtThreadId >= 0 ? collectionFarArtWakeSema : collectionArtWakeSema;
  if (wakeSema < 0) return;
  for (int i = 0; i < COLLECTION_PREFETCH_COUNT; i++) {
    char path[COLLECTION_ART_PATH];
    int target = collectionArtPrefetchIndex(titles->total, selectedTitleIdx,
                                            collectionPrefetchDirection, i);
    if (target < 0) break;
    if (collectionTitleArtworkPath(titles, target, path, sizeof(path)) < 0 ||
        collectionArtReuseContains(&collectionReuseCache, path) ||
        collectionArtPrefetchAttempted(&collectionReuseCache, path) ||
        activeCollectionCover(path) >= 0) continue;
    size_t minimum = collectionArtPrefetchBytes(&collectionReuseCache, path);
    if (minimum == 0)
      minimum = (PSBBN_PREVIEW_SIZE * PSBBN_PREVIEW_SIZE +
                 PSBBN_THUMBNAIL_SIZE * PSBBN_THUMBNAIL_SIZE + 1U) * sizeof(PSBBNPixel);
    if (!collectionArtPreparePrefetch(&collectionReuseCache, path, minimum)) return;
    collectionArtPrefetchAttempt(&collectionReuseCache, path, 1);
    queueCoverJob(job, path, collectionArtGeneration, wakeSema, COVER_PREFETCH);
    return;
  }
}

static void prioritizeCollectionVisibleArt(TargetList *titles, int selectedTitleIdx) {
  int pending = 0;
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++)
    if (!collectionCoverResolved[i]) pending = 1;
  if (!pending) return;
  PSBBNArtJob *jobs[] = {&collectionArtJob, &collectionFarArtJob};
  for (int j = 0; j < 2; j++) {
    PSBBNArtJob *job = jobs[j];
    if (job->state != 1 || !job->prefetch || job->cancelled) continue;
    int visible = 0;
    for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
      char path[COLLECTION_ART_PATH];
      if (collectionCoverPath(titles, selectedTitleIdx, i, path, sizeof(path)) == 0 &&
          !strcmp(path, job->path)) { visible = 1; break; }
    }
    if (!visible) job->cancelled = 1;
  }
}

typedef enum {
  COLLECTION_ART_NAVIGATING,
  COLLECTION_ART_VIEW_ENTRY,
  COLLECTION_ART_FILTER_ENTRY,
} CollectionArtMode;

static int collectionEntryArtReady(TargetList *titles, int selectedTitleIdx,
                                   CollectionArtMode mode) {
  if (mode == COLLECTION_ART_VIEW_ENTRY)
    return collectionCoversReady(titles, selectedTitleIdx);
  return mode == COLLECTION_ART_FILTER_ENTRY &&
         collectionFocusCoverReady(titles, selectedTitleIdx);
}

static int serviceCollectionCoversInternal(TargetList *titles, int selectedTitleIdx,
                                           int direction, int fastScrolling, int flowOffset,
                                           CollectionArtMode mode) {
  uint8_t nearPriority[PSBBN_COVER_CACHE_COUNT];
  static const uint8_t farPriority[PSBBN_COVER_CACHE_COUNT] = {9, 8, 7, 6, 0, 1, 5, 2, 4, 3};
  if (direction == 0) direction = collectionNavigationDirection;
  planCollectionPrefetch(titles, selectedTitleIdx, direction);
  if (collectionArtForeground) {
    cancelObsoleteCollectionArtJob(&collectionArtJob, titles, selectedTitleIdx);
    cancelObsoleteCollectionArtJob(&collectionFarArtJob, titles, selectedTitleIdx);
  }
  int requestCount = PSBBN_COVER_CACHE_COUNT;
  int entering = mode != COLLECTION_ART_NAVIGATING;
  int entryCached = collectionEntryArtReady(titles, selectedTitleIdx, mode);
  if (mode == COLLECTION_ART_VIEW_ENTRY)
    requestCount = collectionArtEntryPriority(nearPriority, titles->total, selectedTitleIdx);
  else {
    collectionArtPriority(nearPriority, direction, fastScrolling, flowOffset);
    // Give the focused cover its first frame before waking workers for neighbors.
    if (mode == COLLECTION_ART_FILTER_ENTRY)
      requestCount = 1;
  }
  if (collectionArtThreadId >= 0 && titles->total > 0) {
    restoreAvailableCollectionCovers(titles, selectedTitleIdx, nearPriority);
    if (entering)
      entryCached = collectionEntryArtReady(titles, selectedTitleIdx, mode);
    if (collectionArtForeground) prioritizeCollectionVisibleArt(titles, selectedTitleIdx);
    startCollectionFarArtWorker();
    // Drain a retiring far job before waking the hidden preload worker again.
    // Finished results still pass through adoption/reuse even without requests.
    serviceBackgroundCovers(titles, selectedTitleIdx, &collectionArtJob,
                            collectionArtGeneration, collectionArtWakeSema,
                            nearPriority, collectionFarArtThreadId >= 0 ? &collectionFarArtJob : NULL,
                            collectionArtForeground || collectionFarArtJob.state != 1,
                            requestCount);
    int urgent = entering || fastScrolling || direction != 0;
    for (int p = 0; p < 3; p++)
      if (!collectionCoverResolved[nearPriority[p]]) urgent = 1;
    if (collectionFarArtThreadId >= 0)
      serviceBackgroundCovers(titles, selectedTitleIdx, &collectionFarArtJob,
                              collectionArtGeneration, collectionFarArtWakeSema,
                              urgent ? nearPriority : farPriority, &collectionArtJob,
                              collectionArtForeground, requestCount);
    retryMissingFocus(titles, selectedTitleIdx,
                      collectionArtForeground && !entering && !fastScrolling && !flowOffset,
                      &collectionArtJob, collectionArtGeneration, collectionArtWakeSema);
    serviceCollectionForwardPrefetch(titles, selectedTitleIdx, entering);
  } else if (titles->total > 0) {
    // If worker creation failed, yield to the drawing loop after one load.
    for (int p = 0; p < requestCount; p++) {
      int i = nearPriority[p];
      if (collectionCoverResolved[i]) continue;
      char path[255];
      if (collectionCoverPath(titles, selectedTitleIdx, i, path, sizeof(path)) == 0)
        loadPSBBNCoverCacheEntry(titles, selectedTitleIdx, i, 0);
      collectionCoverAttempted[i] = collectionCoverResolved[i] = 1;
      break;
    }
  }
  return entryCached;
}

void serviceCollectionCovers(TargetList *titles, int selectedTitleIdx) {
  serviceCollectionCoversNavigating(titles, selectedTitleIdx, 0, 0, 0);
}

void serviceCollectionCoversNavigating(TargetList *titles, int selectedTitleIdx,
                                      int direction, int fastScrolling, int flowOffset) {
  serviceCollectionCoversInternal(titles, selectedTitleIdx, direction, fastScrolling, flowOffset,
                                  COLLECTION_ART_NAVIGATING);
}

int serviceCollectionEntryCovers(TargetList *titles, int selectedTitleIdx) {
  return serviceCollectionCoversInternal(titles, selectedTitleIdx, 0, 0, 0, COLLECTION_ART_VIEW_ENTRY);
}

int serviceCollectionFilterEntryCovers(TargetList *titles, int selectedTitleIdx) {
  return serviceCollectionCoversInternal(titles, selectedTitleIdx, 0, 0, 0, COLLECTION_ART_FILTER_ENTRY);
}

void serviceOrbitCovers(TargetList *titles, int selectedTitleIdx) {
  static const uint8_t priority[PSBBN_COVER_CACHE_COUNT] = {3, 4, 2, 5, 1, 6, 7, 8, 9, 0};
  if (orbitArtThreadId >= 0 && titles->total > 0) {
    restoreAvailableCollectionCovers(titles, selectedTitleIdx, priority);
    serviceBackgroundCovers(titles, selectedTitleIdx, &orbitArtJob,
                            orbitArtGeneration, orbitArtWakeSema, priority, NULL, 1,
                            PSBBN_COVER_CACHE_COUNT);
    retryMissingFocus(titles, selectedTitleIdx, 1, &orbitArtJob,
                      orbitArtGeneration, orbitArtWakeSema);
  }
}

int collectionCoversReady(TargetList *titles, int selectedTitleIdx) {
  char path[255];
  uint16_t resolvedMask = 0;
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    if (collectionCoverResolved[i] ||
        collectionCoverPath(titles, selectedTitleIdx, i, path, sizeof(path)) < 0)
      resolvedMask |= 1U << i;
  }
  return collectionArtEntryReady(titles->total, selectedTitleIdx, resolvedMask);
}

int collectionFocusCoverReady(TargetList *titles, int selectedTitleIdx) {
  char path[COLLECTION_ART_PATH];
  return collectionCoverResolved[PSBBN_COVER_CACHE_FOCUS] ||
         collectionCoverPath(titles, selectedTitleIdx, PSBBN_COVER_CACHE_FOCUS,
                             path, sizeof(path)) < 0;
}

int collectionCoverMissing(int cacheIdx) {
  if (cacheIdx < 0 || cacheIdx >= PSBBN_COVER_CACHE_COUNT)
    return 0;
  // An unresolved asynchronous request is still loading, not missing.
  return !psbbnCoverLoaded[cacheIdx] &&
         collectionCoverResolved[cacheIdx];
}

static void setCollectionCoverResidentSize(int cacheIdx, int level) {
  GSTEXTURE *texture = psbbnCoverTextures[cacheIdx];
  if (!psbbnCoverLoaded[cacheIdx] || psbbnCoverSourcePixels[cacheIdx] == NULL ||
      collectionCoverThumbnailPixels[cacheIdx] == NULL ||
      collectionCoverPreviewPixels[cacheIdx] == NULL ||
      collectionCoverResidentLevel[cacheIdx] == level)
    return;
  if (texture->Vram != 0)
    gsKit_TexManager_free(gsGlobal, texture);
  texture->Vram = 0;
  texture->VramClut = 0;
  texture->Mem = level == 2 ? psbbnCoverSourcePixels[cacheIdx] :
                 level == 1 ? collectionCoverPreviewPixels[cacheIdx] :
                              collectionCoverThumbnailPixels[cacheIdx];
  texture->Width = level == 2 ? psbbnCoverSourceWidth[cacheIdx] :
                   level == 1 ? PSBBN_PREVIEW_SIZE : PSBBN_THUMBNAIL_SIZE;
  texture->Height = level == 2 ? psbbnCoverSourceHeight[cacheIdx] :
                    level == 1 ? PSBBN_PREVIEW_SIZE : PSBBN_THUMBNAIL_SIZE;
  collectionCoverResidentLevel[cacheIdx] = level;
}

int prepareCollectionCoverTexture(int cacheIdx) {
  if (cacheIdx < 0 || cacheIdx >= PSBBN_COVER_CACHE_COUNT ||
      !psbbnCoverLoaded[cacheIdx])
    return 0;
  GSTEXTURE *texture = psbbnCoverTextures[cacheIdx];
  size_t capacity = collectionTexturePoolCapacity();
  if (texture == NULL || texture->Mem == NULL ||
      texture->Width <= 0 || texture->Height <= 0 || texture->Clut != NULL)
    return 0;
  // These cover textures are RGBA, with no CLUT. Check GS allocation size,
  // including block padding, rather than just width * height * four.
  if (gsKit_texture_size(texture->Width, texture->Height, texture->PSM) <= capacity)
    return 1;
  if (collectionTextureBytes(PSBBN_PREVIEW_SIZE, PSBBN_PREVIEW_SIZE) <= capacity &&
      collectionCoverPreviewPixels[cacheIdx] != NULL) {
    setCollectionCoverResidentSize(cacheIdx, 1);
  } else if (collectionTextureBytes(PSBBN_THUMBNAIL_SIZE, PSBBN_THUMBNAIL_SIZE) <= capacity &&
      collectionCoverThumbnailPixels[cacheIdx] != NULL) {
    setCollectionCoverResidentSize(cacheIdx, 0);
  }
  return gsKit_texture_size(texture->Width, texture->Height, texture->PSM) <= capacity;
}

void updateCollectionCoverResidency(int flowOffset) {
  int closest = -1, nextClosest = -1;
  int closestDistance = 0x7fffffff, nextDistance = 0x7fffffff;
  int desired[PSBBN_COVER_CACHE_COUNT] = {0};
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    int position = (i - PSBBN_COVER_CACHE_FOCUS) * 1000 + flowOffset;
    int distance = position < 0 ? -position : position;
    if (!psbbnCoverLoaded[i])
      continue;
    if (distance < closestDistance) {
      nextClosest = closest;
      nextDistance = closestDistance;
      closest = i;
      closestDistance = distance;
    } else if (distance < nextDistance) {
      nextClosest = i;
      nextDistance = distance;
    }
  }
  // Keep the next and previous covers at 128 pixels, with full detail on the
  // focal cover and its moving partner. Demote first to limit peak GS use.
  if (PSBBN_COVER_CACHE_FOCUS > 0)
    desired[PSBBN_COVER_CACHE_FOCUS - 1] = 1;
  if (PSBBN_COVER_CACHE_FOCUS + 1 < PSBBN_COVER_CACHE_COUNT)
    desired[PSBBN_COVER_CACHE_FOCUS + 1] = 1;
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    int position = (i - PSBBN_COVER_CACHE_FOCUS) * 1000 + flowOffset;
    int distance = position < 0 ? -position : position;
    if (distance <= 1500)
      desired[i] = 1;
  }
  if (closest >= 0)
    desired[closest] = 2;
  if (flowOffset != 0 && nextClosest >= 0)
    desired[nextClosest] = 2;
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    if (collectionCoverResidentLevel[i] > desired[i])
      setCollectionCoverResidentSize(i, desired[i]);
  }
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    if (collectionCoverResidentLevel[i] < desired[i])
      setCollectionCoverResidentSize(i, desired[i]);
  }
}

// Orbit held input can leave the rendered focal point behind the logical
// selection. Keep its two nearest covers full-size and nearby covers at 128.
// Demote first to avoid a temporary third full-size GS allocation.
void updatePSBBNCoverResidency(int flowOffset) {
  int closest = -1;
  int nextClosest = -1;
  int closestDistance = 0x7FFFFFFF;
  int nextClosestDistance = 0x7FFFFFFF;
  int desired[PSBBN_COVER_CACHE_COUNT] = {0};

  for (int cacheIdx = 0; cacheIdx < PSBBN_COVER_CACHE_COUNT; cacheIdx++) {
    int position;
    int distance;

    if (!psbbnCoverLoaded[cacheIdx])
      continue;
    position = (cacheIdx - PSBBN_COVER_CACHE_FOCUS) * 1000 + flowOffset;
    distance = (position < 0) ? -position : position;
    if (distance <= 1500)
      desired[cacheIdx] = 1;
    if (distance < closestDistance) {
      nextClosest = closest;
      nextClosestDistance = closestDistance;
      closest = cacheIdx;
      closestDistance = distance;
    } else if (distance < nextClosestDistance) {
      nextClosest = cacheIdx;
      nextClosestDistance = distance;
    }
  }

  if (closest >= 0)
    desired[closest] = 2;
  if (nextClosest >= 0)
    desired[nextClosest] = 2;
  for (int cacheIdx = 0; cacheIdx < PSBBN_COVER_CACHE_COUNT; cacheIdx++) {
    if (collectionCoverResidentLevel[cacheIdx] > desired[cacheIdx])
      setCollectionCoverResidentSize(cacheIdx, desired[cacheIdx]);
  }
  for (int cacheIdx = 0; cacheIdx < PSBBN_COVER_CACHE_COUNT; cacheIdx++) {
    if (collectionCoverResidentLevel[cacheIdx] < desired[cacheIdx])
      setCollectionCoverResidentSize(cacheIdx, desired[cacheIdx]);
  }
}

void artCacheShutdown(void) {
  releaseCollectionPs1Frame();
  releaseCollectionCornerArt();
  clearOrbitCoverHandoffs();
  stopClassicArtWorker();
  stopCollectionFarArtWorker(NULL, 0);
  stopCollectionArtWorker();
  collectionArtForeground = 0;
  genreCoverArt = 0;
  stopOrbitArtWorker();
  stopGridArtWorker();
  stopScrollArtWorker();
  releaseOrbsArt();
  collectionArtReuseClear(&collectionReuseCache);
  collectionNavigationDirection = 0;
  for (int i = 0; i < ORBS_LOGO_CACHE_COUNT; i++) {
    if (orbsLogoTextures[i] != NULL) {
      free(orbsLogoTextures[i]->Mem);
      free(orbsLogoTextures[i]->Clut);
      free(orbsLogoTextures[i]);
      orbsLogoTextures[i] = NULL;
    }
    orbsLogoLoaded[i] = 0;
    orbsLogoTargets[i] = -1;
  }
  if (coverTexture != NULL) {
    free(coverTexture->Mem);
    free(coverTexture->Clut);
    free(coverTexture);
    coverTexture = NULL;
  }
  if (classicPreviousCoverTexture != NULL) {
    free(classicPreviousCoverTexture->Mem);
    free(classicPreviousCoverTexture->Clut);
    free(classicPreviousCoverTexture);
    classicPreviousCoverTexture = NULL;
  }
  if (discTexture != NULL) {
    free(discTexture->Mem);
    free(discTexture->Clut);
    free(discTexture);
    discTexture = NULL;
  }
  for (int i = 0; i < PSBBN_COVER_CACHE_COUNT; i++) {
    if (psbbnCoverTextures[i] != NULL) {
      clearCollectionCoverSlot(i, 0);
      free(psbbnCoverTextures[i]);
      psbbnCoverTextures[i] = NULL;
    }
  }
  for (int i = 0; i < CASE_GRID_PAGE_SIZE; i++) {
    if (gridCoverTextures[i] != NULL) {
      free(gridCoverTextures[i]->Mem);
      free(gridCoverTextures[i]->Clut);
      free(gridCoverTextures[i]);
      gridCoverTextures[i] = NULL;
    }
    gridCoverLoaded[i] = 0;
  }
  clearGridThumbnails();
  if (gridSelectedTexture != NULL) {
    free(gridSelectedTexture->Mem);
    free(gridSelectedTexture->Clut);
    free(gridSelectedTexture);
    gridSelectedTexture = NULL;
  }
  gridSelectedLoaded = 0;
  gridSelectedStatus = 0;
  gridSelectedPath[0] = '\0';
}
