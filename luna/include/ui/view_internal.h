// Original LUNA code: Danny Nunez (dnunezx) 2026
#ifndef LUNA_UI_VIEW_INTERNAL_H
#define LUNA_UI_VIEW_INTERNAL_H

#include "ui/graphics.h"
#include "ui/navigation.h"
#include "ui/art_cache.h"
#include "ui/views.h"
#include "ui/view_scroll.h"
#include <stdint.h>

extern char lineBuffer[255];
extern const int keepoutArea;
extern const int headerHeight;
extern const int footerHeight;
PromptBar uiLibraryPrompts(int canLaunch);
uint32_t uiNowMs(void);
int discWave(uint32_t phase);
void holdClassicDiscRotation(uint32_t resumeMs);
int psbbnFieldStableY(int y);
void drawGlassDiamond(int centerX, int centerY, int radius, int z, uint64_t color);
void drawOrbitalDisc(int centerX, int centerY, int radius, int z,
                     uint64_t centerColor, uint64_t edgeColor);
void drawSharedLibraryBackground(uint32_t frameNowMs);
int uiBorrowBackgroundWorkPages(GSTEXTURE *pages);
int uiBorrowCubeGlassMaps(GSTEXTURE **bump, GSTEXTURE **reflection, u32 *workZ);
void drawPSBBNFocusGlow(int left, int top, int rowRight, int textRight);
int orbitVisibleTitleIndex(void);
// Linear carousels repeat a game every 'total' slots, 1000 units per slot.
// Only the nearest repeat on either side can win. Ties favor the lower slot.
static inline int isNearestTitleSlot(int total, int slots, int slot, int position) {
  if (total >= slots) return 1;
  const int midpoint = total * 500;
  if (slot >= total && position >= midpoint) return 0;
  if (slot + total < slots && position < -midpoint) return 0;
  return 1;
}

int drawCollectionFramedCover(GSTEXTURE *cover, TargetPlatform platform,
                              const float corners[4][2], int z, uint64_t color);
enum { LIBRARY_TITLE_BYTES = 255 };
void formatPSBBNTitle(const char *source, char destination[LIBRARY_TITLE_BYTES], int maxWidth);
void getClassicCoverSize(int square, int *width, int *height);

#endif
