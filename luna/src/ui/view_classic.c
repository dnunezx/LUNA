#include "ui/animation.h"
// Original LUNA code: Danny Nunez (dnunezx) 2026
#include "ui/view_internal.h"
#include "ui/language.h"
#include "ui/library_focus.h"
#include "ui/underground.h"
#include <stdio.h>

#define DIV_ROUND(n, d) (n + (d - 1)) / d
#define COVER_ART_RATIO_W 7
#define COVER_ART_RATIO_H 10
#define COVER_ART_MAX_WIDTH 140
#define COVER_ART_LOWER_RESERVE 96
#define COVER_ART_VERTICAL_OFFSET -4
#define OVERLAP_LAYOUT_VERTICAL_OFFSET -8
#define DISC_ART_SIZE 112
#define DISC_ROTATION_PERIOD_MS 30000
#define CLASSIC_SELECTION_GLOW_DURATION_MS 110
#define CLASSIC_GLOW_ROW_SCALE 256

static int coverArtX2;
static int coverArtY2;
static int coverArtX1;
static int coverArtY1;
static int discArtX2;
static int discArtY2;
static int discArtX1;
static int discArtY1;
static int classicArtOverlap;
static int classicSquareCover;
#ifdef LUNA_CAMERA_ANIMATIONS
void lunaCameraClassicBounds(float rect[4]) {
  rect[0] = coverArtX1;
  rect[1] = coverArtY1;
  rect[2] = coverArtX2 - coverArtX1;
  rect[3] = coverArtY2 - coverArtY1;
}
#endif

static void drawClassicGlowLayer(int centerX, int centerY, int radiusX, int radiusY,
                                 int z, uint64_t centerColor) {
  int point;
  const uint64_t transparent = glassPresetColor(0x18, 0xA8, 0xF0, 0x00);

  for (point = 0; point < 16; point++) {
    int next = (point + 1) & 15;
    uint32_t phase = (uint32_t)point << 12;
    uint32_t nextPhase = (uint32_t)next << 12;
    int x1 = centerX + (discWave(phase + (8 << 11)) * radiusX) / 127;
    int y1 = centerY + (discWave(phase) * radiusY) / 127;
    int x2 = centerX + (discWave(nextPhase + (8 << 11)) * radiusX) / 127;
    int y2 = centerY + (discWave(nextPhase) * radiusY) / 127;
    gsKit_prim_triangle_gouraud(gsGlobal, centerX, centerY, x1, y1, x2, y2,
                                z, centerColor, transparent, transparent);
  }
}

void drawPSBBNFocusGlow(int left, int top, int rowRight, int textRight) {
  const int lineHeight = getFontLineHeight();
  const int glowLeft = left - 10;
  int glowRight = textRight + 18;
  int centerX;
  int centerY;
  int radiusX;
  int lobeX;
  int lastLobeX;

  if (textRight > rowRight - 12)
    textRight = rowRight - 12;
  if (glowRight > rowRight)
    glowRight = rowRight;
  if (glowRight < left + 28)
    glowRight = left + 28;
  centerX = (glowLeft + glowRight) / 2;
  centerY = top + lineHeight / 2;
  radiusX = (glowRight - glowLeft) / 2;

  // Layered radial falloff keeps the selected title luminous without a bar,
  // beam, hard edge, or visible horizontal rule.
  drawClassicGlowLayer(centerX, centerY, radiusX, lineHeight, 2,
                       glassPresetColor(0x08, 0x54, 0xA0, 0x28));

  // Overlapping radial lobes carry a consistent glow beneath every visible
  // character while retaining a completely soft, non-rectilinear silhouette.
  lastLobeX = textRight - 12;
  if (lastLobeX < left + 4)
    lastLobeX = left + 4;
  if (lastLobeX > rowRight - 30)
    lastLobeX = rowRight - 30;
  for (lobeX = left + 4; lobeX < lastLobeX; lobeX += 28)
    drawClassicGlowLayer(lobeX, centerY, 30, lineHeight * 3 / 4, 3,
                         glassPresetColor(0x28, 0xB8, 0xF0, 0x24));
  drawClassicGlowLayer(lastLobeX, centerY, 30, lineHeight * 3 / 4, 3,
                       glassPresetColor(0x28, 0xB8, 0xF0, 0x24));
  drawClassicGlowLayer(left + 4, centerY, 18, lineHeight / 2, 4,
                       glassPresetColor(0xE0, 0xFA, 0xFF, 0x40));
}

static void drawFavoriteDot(int centerX, int centerY, int z, uint64_t color) {
  // A five-pixel cross reads as a round dot after native interlaced output.
  gsKit_prim_sprite(gsGlobal, centerX - 1, centerY, centerX + 2, centerY + 1, z, color);
  gsKit_prim_sprite(gsGlobal, centerX, centerY - 1, centerX + 1, centerY + 2, z, color);
}

static void drawFavoriteMarker(int centerX, int centerY, int z) {
  const uint64_t color = GS_SETREG_RGBA(0xE8, 0xEE, 0xF2, 0x68);

  // Two points form the upper base; the centered lower point forms the tip.
  drawFavoriteDot(centerX - 3, centerY - 2, z, color);
  drawFavoriteDot(centerX + 3, centerY - 2, z, color);
  drawFavoriteDot(centerX, centerY + 3, z, color);
}

static uint32_t classicDiscPausedMs;
static uint32_t classicDiscLastFrameMs;

static uint32_t discRotationPhase(uint32_t frameNowMs) {
  if(lunaAnimationInstant(LUNA_ANIM_ARTWORK))return 0;
  frameNowMs=lunaAnimationNow(LUNA_ANIM_CLOCK_ARTWORK,frameNowMs);
  return (uint32_t)(((uint64_t)(frameNowMs - classicDiscPausedMs) << 16) /
                    DISC_ROTATION_PERIOD_MS);
}

void holdClassicDiscRotation(uint32_t resumeMs) {
  // Options displays the last library frame as a still image. Keep the next
  // live disc frame at that same angle instead of advancing while hidden.
  if(!lunaAnimationInstant(LUNA_ANIM_ARTWORK))
    classicDiscPausedMs += lunaAnimationElapsed(LUNA_ANIM_ARTWORK,resumeMs - classicDiscLastFrameMs);
}

typedef struct {
  int row, width;
} ClassicGlowPose;

static ClassicGlowPose classicGlowAt(ClassicGlowPose from, ClassicGlowPose to,
                                    uint32_t elapsedMs) {
  const uint32_t elapsed = lunaAnimationElapsed(LUNA_ANIM_LIBRARY_MOVE, elapsedMs);
  if (elapsed >= CLASSIC_SELECTION_GLOW_DURATION_MS)
    return to;
  // Ease the right edge with the row while the left edge follows the list.
  const int t = (int)((elapsed * 1000ULL) / CLASSIC_SELECTION_GLOW_DURATION_MS);
  const int progress = (int)(((int64_t)t * t * (3000 - 2 * t)) / 1000000);
  return (ClassicGlowPose){
    from.row + (to.row - from.row) * progress / 1000,
    from.width + (to.width - from.width) * progress / 1000
  };
}

static void drawClassicTitleFocus(LibraryFocus *games, int selected, int pageStart,
                                  int left, int listStartY, int limit, int width) {
  static ClassicGlowPose from, to;
  static int previousPageStart;
  static uint32_t startMs;
  // Game Options freezes the artwork timestamp. Keep the selector clock live.
  const uint32_t now = uiNowMs();
  const ClassicGlowPose target = {(selected - pageStart) * CLASSIC_GLOW_ROW_SCALE, width};
  if (!games->plane.active || games->generation != uiLibraryFocusGeneration() ||
      now - games->lastFrame > 500 || previousPageStart != pageStart) {
    from = target;
    startMs = now;
  } else if (target.row != to.row) {
    // A second press can arrive before the last slide has finished.
    from = classicGlowAt(from, to, now - startMs);
    startMs = now;
  }
  previousPageStart = pageStart;
  to = target;
  const ClassicGlowPose pose = classicGlowAt(from, to, now - startMs);
  const int line = getFontLineHeight();
  const int top = listStartY + pose.row * line / CLASSIC_GLOW_ROW_SCALE;
  // One persistent selector keeps the shared idle pulse running across rows.
  // Passing a different focus ID would contract and fade it on each press.
  if (!libraryFocusDraw(games, now, 0, left + pose.width * .5f, top + line * .5f,
                        pose.width, line, 5, 1, 1))
    drawPSBBNFocusGlow(left, top, limit, left + pose.width);
}

void getClassicCoverSize(int square, int *width, int *height) {
  *width = gsGlobal->Width * 22 / 100;
  if (*width > COVER_ART_MAX_WIDTH)
    *width = COVER_ART_MAX_WIDTH;
  *height = square ? *width : (*width * COVER_ART_RATIO_H) / COVER_ART_RATIO_W;
}

void calculateCoverArtGeometry(void) {
  const int top = headerHeight + 8;
  const int bottom = gsGlobal->Height - footerHeight - 8;
  const int availableHeight = bottom - top;
  int coverWidth;
  int coverHeight;
  int stackHeight;
  int stackTop;

  getClassicCoverSize(classicSquareCover, &coverWidth, &coverHeight);
  coverArtX2 = gsGlobal->Width - keepoutArea - 10;
  coverArtX1 = coverArtX2 - coverWidth;
  discArtX1 = (coverArtX1 + coverArtX2 - DISC_ART_SIZE) / 2;
  discArtX2 = discArtX1 + DISC_ART_SIZE;
  if (classicArtOverlap) {
    // Keep the cover at its established overlap position in NTSC and PAL,
    // then lower only the disc so the cover hides its bottom half.
    const int coverAnchorHeight = DISC_ART_SIZE * 2 / 3;
    stackHeight = coverAnchorHeight + coverHeight;
    stackTop = top + (availableHeight - stackHeight) / 2 + COVER_ART_VERTICAL_OFFSET +
               OVERLAP_LAYOUT_VERTICAL_OFFSET;
    coverArtY1 = stackTop + coverAnchorHeight;
    discArtY1 = coverArtY1 - DISC_ART_SIZE / 2;
  } else {
    // Preserve the original positions exactly when the setting is off.
    stackHeight = coverHeight + COVER_ART_LOWER_RESERVE;
    stackTop = top + (availableHeight - stackHeight) / 2;
    coverArtY1 = stackTop + COVER_ART_VERTICAL_OFFSET;
    const int classicPanelBottom = gsGlobal->Height - footerHeight + 2;
    discArtY1 = (coverArtY1 + coverHeight + classicPanelBottom - DISC_ART_SIZE) / 2;
  }
  coverArtY2 = coverArtY1 + coverHeight;
  discArtY2 = discArtY1 + DISC_ART_SIZE;
}

void setClassicArtOverlap(int overlap) {
  classicArtOverlap = overlap != 0;
  if (gsGlobal != NULL)
    calculateCoverArtGeometry();
}

static void updateClassicCoverGeometry(const Target *target) {
  int square = target != NULL && target->platform == TARGET_PS1 &&
               getPs1CaseStyle() == PS1_CASE_SQUARE;
  if (square != classicSquareCover) {
    classicSquareCover = square;
    calculateCoverArtGeometry();
  }
}



static void drawDiscOutline(int centerX, int centerY, int radius, int z, uint64_t color) {
  for (int i = 0; i < 32; i++) {
    int next = (i + 1) & 31;
    int x1 = centerX + (discWave((uint32_t)((i + 8) & 31) << 11) * radius) / 127;
    int y1 = centerY + (discWave((uint32_t)i << 11) * radius) / 127;
    int x2 = centerX + (discWave((uint32_t)((next + 8) & 31) << 11) * radius) / 127;
    int y2 = centerY + (discWave((uint32_t)next << 11) * radius) / 127;
    gsKit_prim_line(gsGlobal, x1, y1, x2, y2, z, color);
  }
}


static void drawClassicDisc(GSTEXTURE *disc, uint32_t frameNowMs) {
  const int centerX = (discArtX1 + discArtX2) / 2;
  const int centerY = (discArtY1 + discArtY2) / 2;
  const int radius = DISC_ART_SIZE / 2;
  const int outlineZ = classicArtOverlap ? 3 : 4;
  const int textureZ = classicArtOverlap ? 4 : 6;

  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
  if (disc == NULL) {
    const int silhouetteZ = classicArtOverlap ? 4 : 5;
    drawDiscOutline(centerX, centerY, radius, silhouetteZ,
                    glassPresetColor(0x70, 0xB8, 0xD8, 0x22));
    drawDiscOutline(centerX, centerY, 7, silhouetteZ,
                    glassPresetColor(0x90, 0xD0, 0xE8, 0x1C));
    return;
  }

  drawOrbitalDisc(centerX, centerY, radius + 8, classicArtOverlap ? 2 : 3,
                  glassPresetColor(0x44, 0xB8, 0xF0, 0x0D),
                  glassPresetColor(0x28, 0x68, 0xB0, 0x02));
  drawDiscOutline(centerX, centerY, radius + 5, outlineZ,
                  glassPresetColor(0x78, 0xD8, 0xFF, 0x20));
  drawDiscOutline(centerX, centerY, radius + 2, outlineZ,
                  glassPresetColor(0x38, 0x88, 0xC8, 0x18));

  const uint32_t phase = discRotationPhase(frameNowMs);
  const float sine = (float)discWave(phase) / 127.0f;
  const float cosine = (float)discWave(phase + (8 << 11)) / 127.0f;
  const float half = (float)DISC_ART_SIZE / 2.0f;
  const float upperLeftX = centerX + half * (sine - cosine);
  const float upperLeftY = centerY - half * (sine + cosine);
  const float upperRightX = centerX + half * (cosine + sine);
  const float upperRightY = centerY + half * (sine - cosine);
  const float lowerLeftX = centerX - half * (cosine + sine);
  const float lowerLeftY = centerY + half * (cosine - sine);
  const float lowerRightX = centerX + half * (cosine - sine);
  const float lowerRightY = centerY + half * (sine + cosine);

  // Disc labels are decoded to a true RGBA texture. Reject fully transparent
  // texels so their PNG corners remain invisible while the quad rotates.
  const int previousAlphaTest = gsGlobal->Test->ATST;
  const int previousAlphaReference = gsGlobal->Test->AREF;
  const int previousAlphaFail = gsGlobal->Test->AFAIL;
  if (!bindTextureSafe(gsGlobal, disc))
    return;
  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
  gsGlobal->Test->ATST = 2;
  gsGlobal->Test->AREF = 0x80;
  gsGlobal->Test->AFAIL = 0;
  gsKit_set_primalpha(gsGlobal, GS_BLEND_BACK2FRONT, 0);
  gsKit_set_test(gsGlobal, GS_ATEST_ON);
  gsKit_prim_quad_texture(gsGlobal, disc, upperLeftX, upperLeftY, 0.0f, 0.0f, upperRightX, upperRightY, disc->Width - 1, 0.0f,
                          lowerLeftX, lowerLeftY, 0.0f, disc->Height - 1, lowerRightX, lowerRightY, disc->Width - 1,
                          disc->Height - 1, textureZ, GS_SETREG_RGBA(0x80, 0x80, 0x80, 0x80));
  gsGlobal->Test->ATST = previousAlphaTest;
  gsGlobal->Test->AREF = previousAlphaReference;
  gsGlobal->Test->AFAIL = previousAlphaFail;
  gsKit_set_test(gsGlobal, GS_ATEST_ON);
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
}

static void drawClassicCoverTexture(GSTEXTURE *cover, int z) {
  if (!bindTextureSafe(gsGlobal, cover))
    return;
  gsGlobal->PrimAlphaEnable = GS_SETTING_OFF;
  gsKit_prim_sprite_texture(gsGlobal, cover, coverArtX1, coverArtY1, 0.0f, 0.0f,
                            coverArtX2, coverArtY2, cover->Width, cover->Height,
                            z, GS_SETREG_RGBA(0x80, 0x80, 0x80, 0x80));
  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
}

void drawTitleList(TargetList *titles, int selectedTitleIdx, int maxTitlesPerPage,
                   const Target *displayedArtTarget,
                   GSTEXTURE *selectedTitleCover, GSTEXTURE *selectedTitleDisc,
                   const uint8_t *favoriteFlags, int favoritesOnly, int coverPending,
                   int listEntryProgress,
                   uint32_t frameNowMs,
                   const char *nextViewLabel) {

  classicDiscLastFrameMs = frameNowMs;
  // Retained artwork keeps its own case shape until its replacement is adopted.
  updateClassicCoverGeometry(displayedArtTarget != NULL ? displayedArtTarget :
                              getTargetByIdx(titles, selectedTitleIdx));

  // Favorites already supplies a filtered array and a maintained title count.
  int displayTotal = titles->total;
  int selectedDisplayIdx = selectedTitleIdx;
  int curPage = (selectedDisplayIdx >= 0) ? selectedDisplayIdx / maxTitlesPerPage : 0;
  int pageCount = DIV_ROUND(displayTotal, maxTitlesPerPage);
  if (pageCount < 1)
    pageCount = 1;

  // Draw header and footer
  int titleY = headerHeight;
  int baseX = keepoutArea + 10;
  drawSharedLibraryBackground(frameNowMs);
  const int underground = uiUndergroundIsGlass(getGlassColorPreset());
  // Borderless translucent fields preserve legibility over the orbital scene
  // without restoring the panel shine or any horizontal/vertical edge rules.
  gsKit_prim_sprite(gsGlobal, keepoutArea, headerHeight, coverArtX1 - 8,
                    gsGlobal->Height - footerHeight + 2, 1,
                    underground ? uiUndergroundTintColor(5, 2, 5, 0x20) :
                                  glassPresetColor(0x05, 0x0D, 0x22, 0x4C));
  gsKit_prim_sprite(gsGlobal, coverArtX1 - 4, headerHeight, coverArtX2 + 4,
                    gsGlobal->Height - footerHeight + 2, 1,
                    underground ? uiUndergroundTintColor(5, 2, 5, 0x20) :
                                  glassPresetColor(0x05, 0x0D, 0x22, 0x4C));
  // One frame per panel, aligned to its fill with the original gutter between.
  uiUndergroundFrameDraw(keepoutArea, headerHeight, coverArtX1 - 8,
                          gsGlobal->Height - footerHeight + 2, 2, 1);
  uiUndergroundFrameDraw(coverArtX1 - 4, headerHeight, coverArtX2 + 4,
                          gsGlobal->Height - footerHeight + 2, 2, 1);
  drawLunaLogo(gsGlobal->Width * .5f, gsGlobal->Height * 20.0f / 480, 3, FontMainColor, 1);
  const int headerY = headerHeight - getFontLineHeight();
  const int classicRight = baseX + getLineWidth(lunaText("List"));
  const int favoriteTextX = classicRight + 22;
  static LibraryFocus tabs, games;
  libraryTabs(&tabs,frameNowMs,favoritesOnly,lunaText("List"),baseX,headerY,
              favoriteTextX,headerY,coverArtX1-12);
  snprintf(lineBuffer, 255, "%d/%d", curPage + 1, pageCount);
  drawUnshadowedLibraryCounter(baseX, headerHeight - getFontLineHeight(), gsGlobal->Width - baseX, 3,
                               COUNTER_PAGE, ALIGN_RIGHT, 1, lineBuffer);

  // Draw title list
  const int listTextX = baseX + (1000 - listEntryProgress) * 64 / 1000;

  titleY += getFontLineHeight() / 2;
  if (favoritesOnly && titles->total == 0) {
    drawTextWindow(listTextX, titleY + getFontLineHeight() * 3, coverArtX1 - 12,
                   titleY + getFontLineHeight() * 5, 6, HeaderTextColor,
                   ALIGN_CENTER, lunaText("NO FAVORITES YET"));
  }
  int pageStart = maxTitlesPerPage * curPage;
  int pageEnd = pageStart + maxTitlesPerPage;
  if (pageEnd > titles->total) pageEnd = titles->total;
  // Draw focus before any row ink, including the neighboring rows it crosses.
  if (selectedTitleIdx >= pageStart && selectedTitleIdx < pageEnd) {
    Target *selected = getTargetByIdx(titles, selectedTitleIdx);
    int limit = coverArtX1 - (favoriteFlags[selected->idx] ? 32 : 12);
    int width = uiMenuInkWidth(selected->name, limit - listTextX);
    drawClassicTitleFocus(&games, selectedDisplayIdx, pageStart, listTextX, titleY, limit, width);
  } else {
    games = (LibraryFocus){0};
  }
  for (int rowIdx = pageStart; rowIdx < pageEnd; rowIdx++) {
    Target *curTitle = getTargetByIdx(titles, rowIdx);
    int titleRight = coverArtX1 - (favoriteFlags[curTitle->idx] ? 32 : 12);
    uiMenuInkDraw(listTextX,titleY,titleRight,6,curTitle->name,0,LUNA_INK_LABEL,
                  selectedTitleIdx == rowIdx ? 1 : .80f);
    titleY += getFontLineHeight();
    if (favoriteFlags[curTitle->idx])
      drawFavoriteMarker(coverArtX1 - 23, titleY - getFontLineHeight() / 2, 7);

  }

  if (classicArtOverlap)
    drawClassicDisc(selectedTitleDisc, frameNowMs);

  const int coverTextureZ = classicArtOverlap ? 6 : 5;
  if (selectedTitleCover == NULL && !coverPending) {
    if (getGlassColorPreset() == GLASS_COLOR_ORIGINAL)
      gsKit_prim_sprite(gsGlobal, coverArtX1, coverArtY1, coverArtX2, coverArtY2,
                        classicArtOverlap ? 6 : 5,
                        GS_SETREG_RGBA(0x04, 0x0C, 0x20, 0x60));
    drawGlassDiamond((coverArtX1 + coverArtX2) / 2, (coverArtY1 + coverArtY2) / 2 - 12, 24,
                     classicArtOverlap ? 7 : 6,
                     glassMissingCoverDiamondColor(0x48));
    drawTextWindow(coverArtX1, coverArtY1, coverArtX2, coverArtY2 + 44,
                   classicArtOverlap ? 7 : 6,
                   glassMissingCoverTextColor(), ALIGN_CENTER,
                   lunaText("COVER\nUNAVAILABLE"));
  }
  if (selectedTitleCover != NULL)
    drawClassicCoverTexture(selectedTitleCover, coverTextureZ);

  if (!classicArtOverlap)
    drawClassicDisc(selectedTitleDisc, frameNowMs);
}
