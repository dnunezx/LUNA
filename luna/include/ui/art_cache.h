// Original LUNA code: Danny Nunez (dnunezx) 2026
#ifndef LUNA_UI_ART_CACHE_H
#define LUNA_UI_ART_CACHE_H

#include "target.h"
#include "ui/navigation.h"
#include <gsKit.h>
#include <stdint.h>

extern GSTEXTURE *coverTexture;
extern GSTEXTURE *classicPreviousCoverTexture;
extern GSTEXTURE *discTexture;
extern GSTEXTURE *psbbnCoverTextures[PSBBN_COVER_CACHE_COUNT];
extern uint8_t psbbnCoverLoaded[PSBBN_COVER_CACHE_COUNT];
extern GSTEXTURE *gridCoverTextures[CASE_GRID_PAGE_SIZE];
extern uint8_t gridCoverLoaded[CASE_GRID_PAGE_SIZE];
extern GSTEXTURE *gridSelectedTexture;
extern uint8_t gridSelectedLoaded;

int artCacheInit(void);
void artCacheShutdown(void);
int libraryArtLoading(void);
int loadCoverArt(struct DeviceMapEntry *device, char *titleID);
void loadGameTitleLogoArt(Target *target, GSTEXTURE *texture);
int loadNextClassicCoverArt(struct DeviceMapEntry *device, char *titleID);
int loadDiscArt(struct DeviceMapEntry *device, char *titleID);
int requestClassicArt(struct DeviceMapEntry *device, char *titleID);
void pumpClassicArtPrefetch(void);
int serviceClassicArt(int *coverAvailable, int *discAvailable);
void cancelClassicArt(void);
void releaseClassicArtVRAM(void);
void releasePSBBNCovers(void);
void releaseGridCovers(void);
void resetGridArt(void);
void closeGridArt(void);
void releaseGridTexture(GSTEXTURE *texture);
void resetGridPage(void);
int loadGridPageStep(TargetList *titles, int pageBase, int *nextSlot, int prioritySlot);
int serviceGridArt(void);
void pauseGridArtRequests(void);
int gridArtIsIdle(void);
int gridPageSlotReady(int slot);
// Returns -1 while loading, 0 for missing artwork, 1 when the cover is ready.
int refreshGridSelectedCover(Target *target);
void refreshPSBBNCovers(TargetList *titles, int selectedTitleIdx, int previousTitleIdx,
                        int useFullResolution);
void refreshCollectionCovers(TargetList *titles, int selectedTitleIdx, int previousTitleIdx);
// Reorder the active Collection window by artwork path after a filter toggle.
void remapCollectionCovers(TargetList *titles, int selectedTitleIdx);
void refreshOrbitCovers(TargetList *titles, int selectedTitleIdx, int previousTitleIdx);
// Retain cached pixels while changing active/background artwork priority.
void setCollectionArtForeground(int foreground);
// Returns whether entry covers were available before scheduling fresh loads.
int serviceCollectionEntryCovers(TargetList *titles, int selectedTitleIdx);
// Same entry behavior with readiness based on the focused cover.
int serviceCollectionFilterEntryCovers(TargetList *titles, int selectedTitleIdx);
void serviceCollectionCovers(TargetList *titles, int selectedTitleIdx);
void serviceCollectionCoversNavigating(TargetList *titles, int selectedTitleIdx,
                                      int direction, int fastScrolling, int flowOffset);
void stopCollectionFarArtWorker(TargetList *titles, int selectedTitleIdx);
void serviceOrbitCovers(TargetList *titles, int selectedTitleIdx);
// Rear-slot replacement keeps a small outgoing cover while the new art fades in.
GSTEXTURE *orbitCoverHandoff(int cacheIdx, uint32_t now, int *outgoingVisibility,
                           int *incomingVisibility);
int collectionCoversReady(TargetList *titles, int selectedTitleIdx);
int collectionFocusCoverReady(TargetList *titles, int selectedTitleIdx);
int collectionCoverMissing(int cacheIdx);
// Returns zero when no cover size can safely be bound to the texture pool.
int prepareCollectionCoverTexture(int cacheIdx);
int getCollectionCoverSourceSize(int cacheIdx,int *width,int *height);
void setGenreCoverArt(int enabled);
void suspendCollectionCovers(void);
void adoptOrbitCoversForCollection(void);
void adoptCollectionCoversForOrbit(void);
void updateCollectionCoverResidency(int flowOffset);
void updatePSBBNCoverResidency(int flowOffset);
void refreshOrbsLogos(TargetList *titles, int selectedTitleIdx);
GSTEXTURE *getScrollLogoTexture(int cacheIdx);
void serviceScrollArt(void);
void refreshScrollCover(Target *target, int fastScrolling, uint32_t now);
GSTEXTURE *getScrollCoverTexture(int *resolved);
void refreshScrollCarouselCovers(TargetList *titles, int selectedTitleIdx, int fastScrolling);
GSTEXTURE *getScrollCarouselCover(int cacheIdx, int *resolved);
void releaseOrbsArt(void);

#endif
