// LUNA 2026
#include "common.h"
#include "ui/display_menu.h"
#include "ui/language.h"
#include "favorites.h"
#include "rocket_favorites.h"
#include "genres.h"
#include "ui/genres_menu.h"
#include "neutrino.h"
#include "cheat_storage.h"
#include "options.h"
#include "ui/ambient.h"
#include "ui/ambient_orbs.h"
#include "ui/neo.h"
#include "ui/wallpapers.h"
#include "ui/underground.h"
#include "ui/art_cache.h"
#include "ui/file_manager.h"
#include "ui/ring_menu.h"
#include "ui/cube_menu.h"
#include "ui/menu_text.h"
#include "ui/appearance.h"
#include "vmc_storage.h"
#include "storage.h"
#include "ui/graphics.h"
#include "ui/handoff.h"
#include "ui/navigation.h"
#ifdef LUNA_CAMERA_ANIMATIONS
#include "ui/camera_transitions.h"
#endif
#include "ui/options_menu.h"
#include "ui/game_options.h"
#include "ui/space_flight.h"
#include "ui/view_scroll.h"
#include "ui/pad.h"
#include "ui/ui.h"
#include "ui/view_internal.h"
#include "ui/view_state.h"
#ifdef LUNA_ENABLE_PSXCORE
#include "luna_psxcore.h"
#endif
#include <dmaKit.h>
#include <errno.h>
#include <gsKit.h>
#include <gsToolkit.h>
#include <kernel.h>
#include <libpad.h>
#include <malloc.h>
#include <ps2sdkapi.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <timer.h>

#define PSBBN_TIMER_TICKS_PER_MS 576ULL
#define LIBRARY_PREV_BUTTON PAD_L1
#define LIBRARY_NEXT_BUTTON PAD_R1
#define LIBRARY_ALPHABET_BUTTON PAD_L2
#define LIBRARY_QUICK_BUTTON PAD_R2
#define LIBRARY_PAGE_BUTTONS (LIBRARY_PREV_BUTTON | LIBRARY_NEXT_BUTTON)
#define LIBRARY_RETURN_BUTTONS (PAD_CROSS | PAD_CIRCLE | PAD_TRIANGLE | PAD_START | \
                                LIBRARY_ALPHABET_BUTTON | LIBRARY_QUICK_BUTTON | LIBRARY_PAGE_BUTTONS)
#define LIBRARY_RETURN_FADE_MS 180
#define CLASSIC_LIST_ENTRY_SLIDE_MS 360
#define LIBRARY_VIEW_ENTRY_MS 320
#define CASE_VIEW_HANDOFF_MS 180
#define QUICK_MENU_SLIDE_MS 200
#define GAME_MODE_TOAST_MS 1800
#define COLLECTION_PRELOAD_IDLE_MS 250
#define ROCKET_CACHE_STARTUP_MS 120000U

void closeUI();
void uiSplashThread();

GSGLOBAL *gsGlobal;
char lineBuffer[255];
static int libraryBackground = LIBRARY_BACKGROUND_STARS;
static int orbsThemeSetting = ORBS_THEME_LUNA;
static int orbsAppearanceSetting = ORBS_APPEARANCE_LUNA;
static int orbsColorSetting = ORBS_COLOR_ORIGINAL;
static int tailsColorSetting = ORBS_COLOR_ORIGINAL;
static uint32_t enabledOrbShapes = ORBS_SHAPES_ALL_MASK;
static int glassColorSetting = GLASS_COLOR_ORIGINAL;
static int fontSetting = UI_FONT_DEJAVU;
static uint32_t splashVisibleStartMs;
static uint32_t libraryReturnFadeStartMs;
static TargetFilter libraryPlatformFilter = TARGET_ALL;
#ifdef LUNA_ENABLE_PSXCORE
static int libraryPlatformFilterLoaded;
#endif

enum {
  QUICK_SHOW_FAVORITES,
  QUICK_TOGGLE_FAVORITE,
  QUICK_OPTIONS,
#ifdef LUNA_ENABLE_PSXCORE
  QUICK_SWITCH_GAMES,
#endif
  QUICK_GENRES,
  QUICK_RANDOM,
  QUICK_ACTION_COUNT
};

// Read-only input hint for the selector. Each view still schedules its own
// movement, including frame-counted repeats and artwork-driven transitions.
static int libraryFocusRepeat;
int uiLibraryFocusRepeating(void) { return libraryFocusRepeat; }

// A new library or view can inherit static selectors from an earlier visit.
static uint32_t libraryFocusGeneration;
uint32_t uiLibraryFocusGeneration(void) { return libraryFocusGeneration; }

static int libraryQuickActionCount(UILibraryView view) {
  return view == UI_VIEW_ORBIT ? QUICK_ACTION_COUNT : QUICK_RANDOM;
}

const int keepoutArea = 20;
const int headerHeight = 40;
const int footerHeight = 60;

uint32_t uiNowMs(void) {
  return (uint32_t)((GetTimerSystemTime() >> 8) / PSBBN_TIMER_TICKS_PER_MS);
}

static int libraryViewEntryProgress(int entryView, UILibraryView view,
                                    uint32_t startMs, uint32_t durationMs, uint32_t now) {
  if (entryView != (int)view)
    return 1000;
  uint32_t elapsed = lunaAnimationElapsed(LUNA_ANIM_VIEW_CHANGE,now - startMs);
  if (elapsed >= durationMs)
    return 1000;
  return lunaNavEase((int)(elapsed * 1000U / durationMs));
}

// The library and Game Options handoff must use identical slots and wording.
PromptBar uiLibraryPrompts(int canLaunch) {
  static ButtonPrompt prompts[5];
  int count = 0;
  prompts[count++] = (ButtonPrompt){ICON_CIRCLE, lunaText("View")};
  prompts[count++] = (ButtonPrompt){ICON_CROSS, canLaunch ? lunaText("Launch") : NULL};
  prompts[count++] = (ButtonPrompt){ICON_START, lunaText("Menu")};
  if (canLaunch) prompts[count++] = (ButtonPrompt){ICON_L2, "A-Z"};
  prompts[count++] = (ButtonPrompt){ICON_R2, lunaText("More")};
  return (PromptBar){NULL, prompts, count};
}

static void drawLibraryFooter(int canLaunch) {
  drawPromptBar(20, gsGlobal->Height - footerHeight + 8,
                gsGlobal->Width - 20, gsGlobal->Height, 8, FooterTextColor,
                uiLibraryPrompts(canLaunch));
}

// The R2 panel accepts shortcuts directly. Show the pressed action during
// its existing exit slide, without adding a cursor or a second input step.
typedef struct {
  LunaMenuFocus focus;
  int action;
} QuickFeedback;

static void libraryStatus(int left,int y,int right,const char *text) {
  int width=uiMenuInkWidth(text,right-left);
  uiMenuInkDraw(left+(right-left-width)/2,y,right,7,text,0,LUNA_INK_LABEL,1);
}

// Translations can provide a second line of instructions below the status.
static void libraryStatusLines(int top,const char *text) {
  const int left=keepoutArea+24,right=gsGlobal->Width-left;
  while(text && *text) {
    char line[256];
    size_t length=strcspn(text,"\n");
    snprintf(line,sizeof(line),"%.*s",(int)length,text);
    libraryStatus(left,top,right,line);
    if(!text[length])break;
    text+=length+1;
    top+=getFontLineHeight();
  }
}

#ifdef LUNA_ENABLE_PSXCORE
static void drawGameModeToast(int left) {
  const char *label = targetFilterLabel(libraryPlatformFilter);
  const int top = 16;
  const int bottom = top + getFontLineHeight() + 16;
  const int textLeft = left + 12;
  const int right = textLeft + uiMenuInkWidth(label,gsGlobal->Width-textLeft-24) + 1 + 12;
  gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
  uiCubeQuickMenuGlassDraw(left, top, right, bottom);
  uiMenuInkDraw(textLeft,top+8,right-12,7,label,0,LUNA_INK_LABEL,1);
  gsKit_set_test(gsGlobal, GS_ZTEST_ON);
}
#endif

#include "library_alphabet.inc"

static int quickActionEnabled(int action,int total) {
  return action==QUICK_SHOW_FAVORITES || action==QUICK_GENRES ||
#ifdef LUNA_ENABLE_PSXCORE
         action==QUICK_SWITCH_GAMES ||
#endif
         (total>0 && (action!=QUICK_RANDOM || total>1));
}

static void drawLibraryQuickMenu(int progress, UILibraryView view,
                                 int favoritesOnly, int isFavorite,
                                 int total, const char *title, QuickFeedback *feedback) {
  if (progress <= 0) return;
#ifdef LUNA_ENABLE_PSXCORE
  char switchGamesLabel[128];
  snprintf(switchGamesLabel, sizeof(switchGamesLabel), lunaText("Switch Games: %s"),
           targetFilterLabel(libraryPlatformFilter));
#endif
  const char *labels[] = {
      favoritesOnly ? lunaText("Show All") : lunaText("Show Favorites"),
      isFavorite ? lunaText("Remove from Favorites") : lunaText("Add to Favorites"),
      lunaText("Options"),
#ifdef LUNA_ENABLE_PSXCORE
      switchGamesLabel,
#endif
      lunaText("Genres"), lunaText("Random")};
  const IconType icons[] = {ICON_CROSS, ICON_CIRCLE, ICON_TRIANGLE,
#ifdef LUNA_ENABLE_PSXCORE
                            ICON_L3,
#endif
                            ICON_SQUARE, ICON_R3};
  int count = libraryQuickActionCount(view);
  int rowHeight = getFontLineHeight() + 10;
  int height = (count + 1) * rowHeight + 16;
  int slide = 354 * (1000 - lunaNavEase(progress)) / 1000;
  int left = gsGlobal->Width - 354 + slide;
  int right = gsGlobal->Width - 20 + slide;
  int top = 16;
  gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
  gsKit_prim_sprite(gsGlobal, 0, 0, gsGlobal->Width, gsGlobal->Height, 0,
                    glassPresetColor(0x00, 0x04, 0x0A, (0x14 * progress) / 1000));
  uiCubeQuickMenuGlassDraw(left, top, right, top + height);
  uiMenuInkDraw(left+16,top+15,right-16,7,
      total>0?title:lunaText(favoritesOnly?"No favorites yet":"No games for this console."),
      0,LUNA_INK_HEADING,1);
  int action=feedback->action;
  if(action>=0 && action<count && quickActionEnabled(action,total) && left<gsGlobal->Width) {
    int x=left+16+getIconWidth(icons[action])+10;
    int y=top+(action+1)*rowHeight+13;
    int width=uiMenuInkWidth(labels[action],right-16-x);
    int edge=right<gsGlobal->Width?right:gsGlobal->Width;
    // Keep the plane in the panel's moving coordinate system.
    uiMenuFocusFollow(&feedback->focus,(x+width*.5f)*640.f/gsGlobal->Width,
                      (y+getFontLineHeight()*.5f)*480.f/gsGlobal->Height);
    gsKit_set_scissor(gsGlobal,GS_SETREG_SCISSOR(left,edge-1,top,top+height-1));
    uiMenuRowFocusRepeat(&feedback->focus,action,0,x,y,width,getFontLineHeight(),1);
    gsKit_set_scissor(gsGlobal,GS_SETREG_SCISSOR(0,gsGlobal->Width-1,0,gsGlobal->Height-1));
  }
  for (int i = 0; i < count; i++) {
    int y = top + (i + 1) * rowHeight + 8;
    int enabled=quickActionEnabled(i,total);
    drawIconWindow(left + 16, y, 0, y + rowHeight, 0,
                   enabled ? FontMainColor : HeaderTextColor, ALIGN_VCENTER, icons[i]);
    uiMenuInkDraw(left+16+getIconWidth(icons[i])+10,y+5,right-16,7,labels[i],0,
                  enabled?LUNA_INK_LABEL:LUNA_INK_DISABLED,1);
  }
  gsKit_set_test(gsGlobal, GS_ZTEST_ON);
}

static const int discSin[32] = {0,   25,  49,  71,  90,  106, 117, 125, 127, 125, 117, 106, 90,  71,  49,  25,
                                0,  -25, -49, -71, -90, -106, -117, -125, -127, -125, -117, -106, -90, -71, -49, -25};

int discWave(uint32_t phase) {
  int index = (phase >> 11) & 31;
  int next = (index + 1) & 31;
  int fraction = (phase >> 3) & 0xFF;
  return discSin[index] + ((discSin[next] - discSin[index]) * fraction) / 256;
}

int psbbnFieldStableY(int y) {
  return (gsGlobal->Interlace == GS_INTERLACED) ? (y & ~1) : y;
}

void initVMode(GSGLOBAL *gsGlobal) {
  // Retain the console's original region for Auto after a runtime mode change.
  static int consoleMode;
  if (!consoleMode) consoleMode = gsGlobal->Mode;
  int mode = LAUNCHER_OPTIONS.vmode == VMODE_NONE ? consoleMode : LAUNCHER_OPTIONS.vmode;
  switch (mode) {
  case GS_MODE_NTSC:
    gsGlobal->Mode = GS_MODE_NTSC;
    gsGlobal->Interlace = GS_INTERLACED;
    gsGlobal->Field = GS_FIELD;
    gsGlobal->Width = 640;
    gsGlobal->Height = 448;
    break;
  case GS_MODE_PAL:
    gsGlobal->Mode = GS_MODE_PAL;
    gsGlobal->Interlace = GS_INTERLACED;
    gsGlobal->Field = GS_FIELD;
    gsGlobal->Width = 640;
    gsGlobal->Height = 512;
    break;
  case GS_MODE_DTV_480P:
    gsGlobal->Mode = GS_MODE_DTV_480P;
    gsGlobal->Interlace = GS_NONINTERLACED;
    gsGlobal->Field = GS_FRAME;
    gsGlobal->Width = 640;
    gsGlobal->Height = 448;
    break;
  default:
  }
}

int uiInit() {
  if (gsGlobal != NULL) {
    closeUI();
  }
  StartTimerSystemTime();
  resetGlassVisuals(uiNowMs());
  resetAmbientOrbsTextures();
  resetNeoBackground();
  resetSpaceFlightTexture();
  resetAnimatedWallpapers();
  gsGlobal = gsKit_init_global();
  if (gsGlobal == NULL)
    return -1;
  initVMode(gsGlobal);
  gsGlobal->PSM = GS_PSM_CT24; // Set color depth to avoid PAL VRAM issues
  gsGlobal->PSMZ = GS_PSMZ_16S;
  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
  gsGlobal->DoubleBuffering = GS_SETTING_ON;
  // Setup TEST register to ignore fully transparent pixels
  gsGlobal->Test->ATST = 7;    // Set alpha test method to NOTEQUAL (pixels with A not equal to AREF pass)
  gsGlobal->Test->AREF = 0x00; // Set reference value to 0x00 (transparent)
  gsGlobal->Test->AFAIL = 0;   // Don't update buffers when test fails

  dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC, D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);

  // Initialize the DMAC
  int res;
  if ((res = dmaKit_chan_init(DMA_CHANNEL_GIF))) {
    gsKit_deinit_global(gsGlobal);
    gsGlobal = NULL;
    return res;
  }

  // Init screen
  gsKit_vram_clear(gsGlobal);
  gsKit_init_screen(gsGlobal);
  gsKit_display_buffer(gsGlobal); // Switch display buffer to avoid garbage appearing on screen
  initSystemConfigCapture();
  if (reserveUIFontVRAM()) {
    closeUI();
    return -1;
  }
  gsKit_TexManager_init(gsGlobal);
  initGlassStarAtlas();
  // Set alpha and mode, clear active buffer
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
  gsKit_set_test(gsGlobal, GS_ATEST_ON);
  gsKit_mode_switch(gsGlobal, GS_ONESHOT);
  gsKit_clear(gsGlobal, BGColor);

  // Initialize resources
  if (initGraphics()) {
    closeUI();
    return -1;
  };

  // Init cover geometry and artwork caches.
  calculateCoverArtGeometry();
  if (artCacheInit()) {
    closeUI();
    return -1;
  }

  return 0;
}

// Invalidates currently loaded texture and loads a new one
// Frees textures and deinits gsKit
void closeUI() {
  if (gsGlobal == NULL)
    return;
  uiCubePanelGlassClose();
  gsKit_queue_exec(gsGlobal);
  gsKit_finish();
  dmaKit_wait_fast();
  uiUndergroundClose();
  artCacheShutdown();
  closeFont();
  gsKit_vram_clear(gsGlobal);
  gsKit_deinit_global(gsGlobal);
  gsGlobal = NULL;
}


// Main UI loop. Displays the target list.
#include "options_library.inc"

int uiLoop(TargetList *titles, Target *curTarget, UILibraryView view, int preparedCollectionIdx) {
  int res = 0;
  uint8_t *allFavoriteFlags = NULL;
  TargetList *allTitles = titles;
  TargetList *favoriteTitles = NULL;
  TargetList *platformTitles = NULL;
  int genresLoaded = 0;
  LunaGenreBrowser genreBrowser = {.genre=-1};
  // Reinitialize UI if video mode doesn't match. A failed rebuild owns no GS.
  if (gsGlobal != NULL && LAUNCHER_OPTIONS.vmode != VMODE_NONE &&
      gsGlobal->Mode != LAUNCHER_OPTIONS.vmode && (res = uiInit()))
    goto exit;
  if ((gsGlobal == NULL) && (res = uiInit())) {
    goto exit;
  }

  // Init gamepad inputs
  initPad();

  if (titles->total == 0) {
    res = uiMainMenuLoop(0,NULL);
    if (res != STORAGE_UI_REFRESH && res != LUNA_DISPLAY_UI_REFRESH) res = 0;
    goto exit;
  }

  int isCoverUninitialized = 1;
  int isDiscUninitialized = 1;
  int selectedTitleIdx = 0;
  int maxTitlesPerPage = (gsGlobal->Height - (headerHeight + footerHeight)) / getFontLineHeight();
  int psbbnCoverBaseIdx = preparedCollectionIdx;
  int psbbnAnimationTargetIdx = -1;
  int psbbnOutgoingTitleIdx = -1;
  int psbbnAnimationStartOffset = 0;
  uint32_t psbbnAnimationStart = 0;
  uint32_t psbbnAnimationDuration = PSBBN_ANIMATION_DURATION_MS;
  uint32_t psbbnAnimationElapsedFrames = 0;
  float flowStartVelocity = 0.0f;
  int flowFreshTap = 0;
  int flowManualGlide = 0;
  LunaCollectionScan collectionScan = {0};
  int collectionVisualTitleIdx = -1;
  int collectionVisualCoverIdx = PSBBN_COVER_CACHE_FOCUS;
  int collectionActionCoverIdx = PSBBN_COVER_CACHE_FOCUS;
  int orbitRandomActive = 0;
  int orbitRandomTargetIdx = -1;
  int orbitRandomDirection = 1;
  uint32_t orbitRandomNextStep = 0;
  int orbitRandomButtonHeld = 0;
  int orbsVisualTitleIdx = -1;
  int favoriteButtonHeld = 0;
  int favoritesTabButtonHeld = 0;
  int favoritesOnly = 0;
  int classicArtRequestedIdx = -1;
  int classicArtSubmittedIdx = -1;
  int classicEntryFirstFramePending = 0;
  Target *classicPrefetchCandidate = NULL;
  Target *classicPrefetchSubmitted = NULL;
  uint32_t classicPrefetchDueMs = 0;
  int classicNavHeld = 0;
  int classicDisplayedCoverAvailable = 0;
  int classicDisplayedDiscAvailable = 0;
  const Target *classicDisplayedArtTarget = NULL;
  int classicEntryListSlideActive = 0;
  uint32_t classicEntryListSlideStartMs = 0;
  uint32_t classicEntryListSlideDurationMs = CLASSIC_LIST_ENTRY_SLIDE_MS;
  int classicArtOverlap = 0;
  int ambientEnabled = 0;
  uint32_t enabledViews = UI_VIEW_DEFAULT_MASK;
  LunaNavRepeatState classicRepeat = {0};
  LunaScrollFast scrollFast = {0};
  int entryView = -1;
  int entryPending = 0;
  int collectionFavoritesEntry = 0;
  int collectionEntryFade = -1;
#ifdef LUNA_CAMERA_ANIMATIONS
  int collectionFromList = 0;
#endif
  uint32_t entryStartMs = 0;
  uint32_t entryDurationMs = LIBRARY_VIEW_ENTRY_MS;
  int caseViewSwitchPending = 0;
  int restoredView = view;
  int restoredIdx = storageRestoreSelection(titles, &restoredView);
  if (restoredIdx >= 0)
    curTarget = getTargetByIdx(titles, restoredIdx);
  view = (UILibraryView)restoredView;
#ifdef LUNA_ENABLE_PSXCORE
  if (!libraryPlatformFilterLoaded) {
    libraryPlatformFilter = loadLastGameMode(curTarget);
    libraryPlatformFilterLoaded = 1;
  }
#endif
  enabledViews = loadEnabledLibraryViews(curTarget);
  if (!(enabledViews & (1U << view)))
    view = lunaNavNextView(view, enabledViews);
  setCollectionArtForeground(lunaNavIsCollection(view));
  if (lunaNavIsCollection(view)) {
    entryView = (int)view;
    entryPending = 1;
  }
  if (view == UI_VIEW_ORBIT)
    resetAmbientOrbsOrbit(uiNowMs());
  if (view == UI_VIEW_3D)
    resetCaseGrid();
  libraryBackground = loadLibraryBackground(curTarget);
  LunaAppearance libraryAppearance;
  loadAppearance(curTarget,&libraryAppearance);
  uiMenuAccentSet((LunaMenuAccent)libraryAppearance.menuAccent);
  uiCubeMenuSetAppearance(&libraryAppearance.menuCubes);
  lunaAnimationApply(&libraryAppearance.animations,uiNowMs());
  lunaSpaceSetSpeed(libraryAppearance.spaceSpeed);
  lunaSpaceSetDepth(libraryAppearance.spaceDepth);
  setNeoAppearance(libraryAppearance.neoSpeed,libraryAppearance.neoDensity,libraryAppearance.neoColor);
  if (setLibraryBackground((LibraryBackground)libraryBackground))
    libraryBackground = LIBRARY_BACKGROUND_STARS;
  orbsThemeSetting = loadAmbientOrbsTheme(curTarget);
  setAmbientOrbsTheme((AmbientOrbsTheme)orbsThemeSetting, uiNowMs());
  enabledOrbShapes = loadEnabledOrbShapes(curTarget);
  setAmbientOrbsShapes(enabledOrbShapes, uiNowMs());
  orbsAppearanceSetting = loadAmbientOrbsAppearance(curTarget);
  if (setAmbientOrbsAppearance((AmbientOrbsAppearance)orbsAppearanceSetting))
    orbsAppearanceSetting = ORBS_APPEARANCE_LUNA;
  orbsColorSetting = loadAmbientOrbsColor(curTarget, ORBS_COLOR_PART_ORBS);
  tailsColorSetting = loadAmbientOrbsColor(curTarget, ORBS_COLOR_PART_TAILS);
  setAmbientOrbsColor(ORBS_COLOR_PART_ORBS,
                      (AmbientOrbsColor)orbsColorSetting);
  setAmbientOrbsColor(ORBS_COLOR_PART_TAILS,
                      (AmbientOrbsColor)tailsColorSetting);
  glassColorSetting = loadGlassColorPreset(curTarget);
  setGlassColorPreset((GlassColorPreset)glassColorSetting);
  fontSetting = loadUIFont(curTarget);
  setPs1CaseStyle(loadPs1CaseStyle(curTarget));
  if (setUIFont((UIFont)fontSetting))
    fontSetting = UI_FONT_DEJAVU;
  ambientEnabled = loadAmbientSoundEnabled(curTarget);
  ambientSetEnabled(ambientEnabled);
  classicArtOverlap = loadClassicArtOverlap(curTarget);
  setClassicArtOverlap(classicArtOverlap);
  setCollectionGameList(loadCollectionGameList(curTarget));
  setCollectionCoverEcho(libraryAppearance.collectionCoverEcho);

  allFavoriteFlags = malloc((size_t)allTitles->total * sizeof(*allFavoriteFlags));
  if (!allFavoriteFlags) {
    res = -ENOMEM;
    goto exit;
  }
  loadFavoriteFlags(allTitles, allFavoriteFlags, (size_t)allTitles->total);
  favoriteTitles = createTargetView(allTitles);
  if (!favoriteTitles || filterTargetView(favoriteTitles, allTitles, TARGET_ALL, allFavoriteFlags)) {
    res = -ENOMEM;
    goto exit;
  }
  rocketFavoritesQueue(favoriteTitles, 0);
  platformTitles = createTargetView(allTitles);
  if (!platformTitles || filterTargetView(platformTitles, allTitles,
                                          libraryPlatformFilter, NULL)) {
    res = -ENOMEM;
    goto exit;
  }
  titles = platformTitles;
  selectedTitleIdx = targetViewIndex(titles, curTarget);
  if (selectedTitleIdx < 0) selectedTitleIdx = 0;
  if (titles->total) curTarget = getTargetByIdx(titles, selectedTitleIdx);
  else { entryPending = 0; entryView = -1; }
  // Collection's startup cache was built against the complete library.
  if (libraryPlatformFilter != TARGET_ALL) {
    releasePSBBNCovers();
    psbbnCoverBaseIdx = -1;
  }

  // Classic textures are unnecessary when restoring another view.
  if (view == UI_VIEW_CLASSIC) {
    isCoverUninitialized = loadCoverArt(curTarget->device, curTarget->id);
    isDiscUninitialized = loadDiscArt(curTarget->device, curTarget->id);
    classicDisplayedCoverAvailable = !isCoverUninitialized;
    classicDisplayedDiscAvailable = !isDiscUninitialized;
    classicDisplayedArtTarget = curTarget;
    if (classicDisplayedDiscAvailable)
      bindTextureSafe(gsGlobal, discTexture);
  }

  // Main UI loop
  int frameCount = 0;
  int prevInput = 0;
  int input = 0;
  int circleButtonHeld = 0;
  int startupInputPending = lunaNavIsCollection(view);
  int collectionCirclePending = 0;
  int optionsTriangleHeld = 0;
  int forceViewSwitch = 0;
  LunaQuickMenu quickMenu = {0};
  QuickFeedback feedback = {.action=-1};
  libraryFocusRepeat=0;
  ++libraryFocusGeneration;
  LibraryAlphabet alphabet = {0};
  int quickPreviousInput = 0;
  int quickDeferredAction = -1;
  int quickMenuProgress = 0;
  uint32_t quickMenuFrameMs = uiNowMs();
  uint32_t collectionPreloadIdleSinceMs = quickMenuFrameMs;
  uint32_t rocketCacheIdleSinceMs = quickMenuFrameMs;
  // A storage rescan or display change can re-enter uiLoop during the same boot.
  static int rocketCacheTimerStarted;
  static uint32_t firstLibraryMs;
  if (!rocketCacheTimerStarted) {
    firstLibraryMs = quickMenuFrameMs;
    rocketCacheTimerStarted = 1;
  }
  const char *quickMenuMessage = NULL;
  uint32_t quickMenuMessageUntil = 0;
#ifdef LUNA_ENABLE_PSXCORE
  int gameModeToastActive = 0;
  uint32_t gameModeToastStartMs = 0;
#endif
  while (1) {
    gsKit_clear(gsGlobal, BGColor);
    gsKit_TexManager_nextFrame(gsGlobal);
    const UILibraryView nextView = lunaNavNextView(view, enabledViews);
    const char *nextViewLabel = nextView == view ? lunaText("Only view") :
                                lunaNavViewLabel(nextView);
    const uint32_t libraryFrameMs = uiNowMs();
    OptionsLibrarySnapshot optionsLibrary={.view=view,.titles=titles,.selected=selectedTitleIdx,
        .maxTitles=maxTitlesPerPage,.favorites=favoritesOnly,.entry=1000,.fade=1000,
        .listEntry=1000,.outgoing=-1,.flags=allFavoriteFlags,.nextLabel=nextViewLabel,.now=libraryFrameMs};

#ifdef LUNA_CAMERA_ANIMATIONS
    lunaCameraViewCheck(view == UI_VIEW_PSBBN,
        titles->total > 0 ? getTargetByIdx(titles, selectedTitleIdx)->idx : -1);
    lunaCameraChannelCheck(view == UI_VIEW_ORBIT,
        titles->total > 0 ? getTargetByIdx(titles, selectedTitleIdx)->idx : -1);
    lunaCameraSceneBegin(quickMenu.open || alphabet.open, uiNowMs());
#endif
    if (titles->total == 0) {
      drawSharedLibraryBackground(uiNowMs());
      libraryStatusLines((headerHeight+gsGlobal->Height-footerHeight)/2-getFontLineHeight(),
                         favoritesOnly ?
                         lunaText("NO FAVORITES IN THIS DISPLAY\nSelect changes favorites; L3 changes platform") :
                         lunaText("NO GAMES IN THIS DISPLAY\nPress L3 to change platform"));
      goto library_view_drawn;
    }

    // A random destination may be far from the current title. Move toward it
    // one adjacent cache position at a time so Orbit recycles nine entries
    // and queues only one new PNG per step instead of ten at once.
    if (view == UI_VIEW_ORBIT && orbitRandomActive && !quickMenu.captured && uiNowMs() >= orbitRandomNextStep) {
      selectedTitleIdx = lunaNavWrap(titles->total, selectedTitleIdx + orbitRandomDirection);
      if (selectedTitleIdx == orbitRandomTargetIdx) {
        orbitRandomActive = 0;
        orbitRandomTargetIdx = -1;
      } else {
        orbitRandomNextStep = uiNowMs() + ORBIT_RANDOM_STEP_MS;
      }
    }
    observeAmbientOrbsSelection(selectedTitleIdx, uiNowMs());

    // Reload target if index has changed
    Target *selectedTarget = getTargetByIdx(titles, selectedTitleIdx);
    if (curTarget != selectedTarget) {
      curTarget = selectedTarget;
      collectionPreloadIdleSinceMs = uiNowMs();
      if (view == UI_VIEW_CLASSIC) {
        classicEntryListSlideActive = 0;
        // Keep input polling light while moving through the list. The old art
        // remains visible, but is not eligible for a launch handoff.
        cancelClassicArt();
        isCoverUninitialized = 1;
        isDiscUninitialized = 1;
        classicArtRequestedIdx = selectedTitleIdx;
        classicArtSubmittedIdx = -1;
      }
    }

    if (lunaNavIsCollection(view) || view == UI_VIEW_ORBIT) {
      if (classicPrefetchCandidate != curTarget) {
        classicPrefetchCandidate = curTarget;
        classicPrefetchDueMs = uiNowMs() + 200;
      }
      if (classicPrefetchSubmitted != curTarget &&
          (int32_t)(uiNowMs() - classicPrefetchDueMs) >= 0 &&
          requestClassicArt(curTarget->device, curTarget->id) == 0)
        classicPrefetchSubmitted = curTarget;
      pumpClassicArtPrefetch();
    }

    if (view == UI_VIEW_CLASSIC && classicArtRequestedIdx == selectedTitleIdx &&
        classicArtSubmittedIdx != selectedTitleIdx && !classicEntryFirstFramePending &&
        !classicNavHeld) {
      if (requestClassicArt(curTarget->device, curTarget->id) == 0) {
        classicArtSubmittedIdx = selectedTitleIdx;
      } else {
        // Keep the original loader available if the worker could not start.
        isCoverUninitialized = loadNextClassicCoverArt(curTarget->device, curTarget->id);
        isDiscUninitialized = loadDiscArt(curTarget->device, curTarget->id);
        classicDisplayedCoverAvailable = !isCoverUninitialized;
        classicDisplayedDiscAvailable = !isDiscUninitialized;
        classicDisplayedArtTarget = curTarget;
        classicArtRequestedIdx = -1;
        // Upload artwork before text is queued so VRAM reuse cannot replace glyphs.
        if (classicDisplayedCoverAvailable)
          bindTextureSafe(gsGlobal, coverTexture);
        if (classicDisplayedDiscAvailable)
          bindTextureSafe(gsGlobal, discTexture);
      }
    }
    if (view == UI_VIEW_CLASSIC && classicArtSubmittedIdx == selectedTitleIdx) {
      int coverAvailable;
      int discAvailable;
      if (serviceClassicArt(&coverAvailable, &discAvailable)) {
        classicDisplayedCoverAvailable = coverAvailable;
        classicDisplayedDiscAvailable = discAvailable;
        classicDisplayedArtTarget = curTarget;
        isCoverUninitialized = !coverAvailable;
        isDiscUninitialized = !discAvailable;
        classicArtRequestedIdx = -1;
        classicArtSubmittedIdx = -1;
        // Adopted textures must be resident before the frame draws its text.
        if (coverAvailable)
          bindTextureSafe(gsGlobal, coverTexture);
        if (discAvailable)
          bindTextureSafe(gsGlobal, discTexture);
      }
    }

    if (view == UI_VIEW_3D) {
      drawCaseGrid(titles, selectedTitleIdx, libraryFrameMs);
    } else if (lunaNavIsCollection(view) || view == UI_VIEW_ORBIT || view == UI_VIEW_ORBS) {
      TargetList *flowTitles = titles;
      int flowSelectedTitleIdx = selectedTitleIdx;
      uint32_t now = uiNowMs();
      int flowOffset;
      int collectionFps = (gsGlobal->Mode == GS_MODE_PAL) ? 50 : 60;

      // Both cover workers return finished thumbnails without making the
      // glide clock wait for file I/O or decoding.
      if (view != UI_VIEW_ORBS) {
        if (psbbnCoverBaseIdx != flowSelectedTitleIdx) {
          if (lunaNavIsCollection(view))
            refreshCollectionCovers(flowTitles, flowSelectedTitleIdx, psbbnCoverBaseIdx);
          else
            refreshOrbitCovers(flowTitles, flowSelectedTitleIdx, psbbnCoverBaseIdx);
        }
        psbbnCoverBaseIdx = flowSelectedTitleIdx;
        if (!lunaNavIsCollection(view))
          serviceOrbitCovers(flowTitles, flowSelectedTitleIdx);
      }
      now = uiNowMs();
      if (psbbnAnimationTargetIdx < 0) {
        psbbnAnimationTargetIdx = flowSelectedTitleIdx;
        psbbnOutgoingTitleIdx = -1;
        psbbnAnimationStartOffset = 0;
        psbbnAnimationStart = now;
        psbbnAnimationDuration = PSBBN_ANIMATION_DURATION_MS;
        psbbnAnimationElapsedFrames = 0;
        flowStartVelocity = 0.0f;
        flowFreshTap = 0;
        flowManualGlide = 0;
      } else if (psbbnAnimationTargetIdx != flowSelectedTitleIdx) {
        int currentOffset = lunaNavIsCollection(view)
            ? lunaNavGlideOffset(psbbnAnimationStartOffset,
                psbbnAnimationElapsedFrames,
                lunaNavDurationFrames(psbbnAnimationDuration, collectionFps),
                flowStartVelocity)
            : lunaNavTimedGlideOffset(psbbnAnimationStartOffset, psbbnAnimationStart,
                                    psbbnAnimationDuration, now, flowStartVelocity);
        int direction = lunaNavDirection(flowTitles->total, psbbnAnimationTargetIdx, flowSelectedTitleIdx);
        float inheritedVelocity = 0.0f;
        if (flowFreshTap && !collectionScan.active &&
            !scrollFast.active && !orbitRandomActive &&
            (lunaNavIsCollection(view) || flowManualGlide) &&
            currentOffset * direction > 0 &&
            psbbnAnimationDuration == PSBBN_ANIMATION_DURATION_MS)
          inheritedVelocity = lunaNavGlideVelocity(psbbnAnimationStartOffset,
              lunaNavIsCollection(view) ? psbbnAnimationElapsedFrames
                                   : now - psbbnAnimationStart,
              lunaNavIsCollection(view)
                  ? lunaNavDurationFrames(psbbnAnimationDuration, collectionFps)
                  : lunaAnimationDuration(LUNA_ANIM_LIBRARY_MOVE, psbbnAnimationDuration),
              flowStartVelocity);
        psbbnOutgoingTitleIdx = psbbnAnimationTargetIdx;
        psbbnAnimationStartOffset = currentOffset + direction * 1000;
        if (lunaNavIsCollection(view) && collectionScan.active) {
          psbbnAnimationStartOffset = collectionScan.heldDirection * 1000;
          psbbnAnimationDuration = COLLECTION_SCAN_STEP_MS;
        } else if (view == UI_VIEW_ORBS && scrollFast.active) {
          psbbnAnimationDuration = SCROLL_FAST_ANIMATION_MS;
        } else if (currentOffset * direction < 0) {
          int reversalDistance = (psbbnAnimationStartOffset < 0) ? -psbbnAnimationStartOffset : psbbnAnimationStartOffset;
          if (reversalDistance > 1000)
            reversalDistance = 1000;
          // Opposite input clears the remaining travel promptly instead of
          // letting two depth directions linger for a full new glide.
          psbbnAnimationDuration = 180 + (reversalDistance * 240) / 1000;
        } else {
          psbbnAnimationDuration = PSBBN_ANIMATION_DURATION_MS;
        }
        flowStartVelocity = lunaNavGlideCarry(psbbnAnimationStartOffset,
            lunaNavIsCollection(view)
                ? lunaNavDurationFrames(psbbnAnimationDuration, collectionFps)
                : lunaAnimationDuration(LUNA_ANIM_LIBRARY_MOVE, psbbnAnimationDuration),
            inheritedVelocity);
        flowManualGlide = !collectionScan.active && !scrollFast.active &&
                          !orbitRandomActive;
        flowFreshTap = 0;
        psbbnAnimationTargetIdx = flowSelectedTitleIdx;
        psbbnAnimationStart = now;
        psbbnAnimationElapsedFrames = 0;
      }

      // Collections advances its glide once per rendered frame.
      flowOffset = lunaNavIsCollection(view)
          ? lunaNavGlideOffset(psbbnAnimationStartOffset,
              psbbnAnimationElapsedFrames,
              lunaNavDurationFrames(psbbnAnimationDuration, collectionFps),
              flowStartVelocity)
          : lunaNavTimedGlideOffset(psbbnAnimationStartOffset, psbbnAnimationStart,
                                  psbbnAnimationDuration, now, flowStartVelocity);
      if (lunaNavIsCollection(view)) {
        if (entryPending) {
          int entryCached = collectionFavoritesEntry
              ? serviceCollectionFilterEntryCovers(flowTitles, flowSelectedTitleIdx)
              : serviceCollectionEntryCovers(flowTitles, flowSelectedTitleIdx);
          // Decide once so fresh completions do not interrupt a cold-entry fade.
          if (collectionEntryFade < 0)
            collectionEntryFade = !entryCached;
        } else
          serviceCollectionCoversNavigating(flowTitles, flowSelectedTitleIdx,
              collectionScan.active ? collectionScan.heldDirection : 0,
              collectionScan.active, flowOffset);
        updateCollectionCoverResidency(flowOffset);
      } else if (view == UI_VIEW_ORBIT)
        updatePSBBNCoverResidency(flowOffset);
      now = uiNowMs();
      if (entryPending &&
          (view == UI_VIEW_ORBIT ||
           (lunaNavIsCollection(view) && (collectionFavoritesEntry
               ? collectionFocusCoverReady(flowTitles, flowSelectedTitleIdx)
               : collectionCoversReady(flowTitles, flowSelectedTitleIdx))))) {
        entryStartMs = now;
        entryPending = 0;
      }
      if (!lunaNavIsCollection(view))
        flowOffset = lunaNavTimedGlideOffset(psbbnAnimationStartOffset, psbbnAnimationStart,
                                          psbbnAnimationDuration, now, flowStartVelocity);
      if (lunaNavIsCollection(view)) {
        collectionVisualCoverIdx = PSBBN_COVER_CACHE_FOCUS;
        if (flowOffset >= 500)
          collectionVisualCoverIdx--;
        else if (flowOffset < -500)
          collectionVisualCoverIdx++;
        int visualRank = lunaNavWrap(flowTitles->total, flowSelectedTitleIdx +
                                    collectionVisualCoverIdx - PSBBN_COVER_CACHE_FOCUS);
        collectionVisualTitleIdx = visualRank;
        int collectionEntryProgress = entryPending ? -1 :
            libraryViewEntryProgress(entryView, view, entryStartMs, entryDurationMs, now);
#ifdef LUNA_CAMERA_ANIMATIONS
        if (collectionFromList)
          collectionEntryProgress = 1000;
#endif
        optionsLibrary.flow=flowOffset; optionsLibrary.outgoing=psbbnOutgoingTitleIdx;
        optionsLibrary.fast=collectionScan.active; optionsLibrary.entry=collectionEntryProgress;
        optionsLibrary.fade=collectionEntryFade; optionsLibrary.now=now;
        if (view == UI_VIEW_COLLECTION_V2)
          drawPSBBNCollectionV2(flowTitles, flowSelectedTitleIdx, flowOffset,
                                favoritesOnly, collectionEntryProgress, now);
        else
          drawPSBBNCollection(flowTitles, flowSelectedTitleIdx, psbbnCoverTextures,
                              flowOffset, psbbnOutgoingTitleIdx, favoritesOnly,
                              collectionScan.active,
                              collectionEntryProgress,
                              collectionEntryFade, now, 0);
      } else if (view == UI_VIEW_ORBIT) {
        optionsLibrary.flow=flowOffset; optionsLibrary.now=now;
        optionsLibrary.entry=libraryViewEntryProgress(entryView,view,entryStartMs,entryDurationMs,now);
        drawOrbit(titles, selectedTitleIdx, psbbnCoverTextures, flowOffset,
                  orbitRandomActive, libraryViewEntryProgress(entryView, view, entryStartMs, entryDurationMs, now),
                  now, nextViewLabel);
      } else {
        int visualFocus = orbsVisualCacheIndex(flowOffset);
        orbsVisualTitleIdx = lunaNavWrap(titles->total,
            selectedTitleIdx + visualFocus - ORBS_LOGO_CACHE_FOCUS);
        refreshScrollCover(getTargetByIdx(titles, orbsVisualTitleIdx),
                            scrollFast.active, uiNowMs());
        serviceScrollArt();
        if (!scrollFast.active) {
          refreshOrbsLogos(flowTitles, flowSelectedTitleIdx);
          serviceScrollArt();
        }
        refreshScrollCarouselCovers(flowTitles, flowSelectedTitleIdx, scrollFast.active);
        now = uiNowMs();
        if (entryPending) {
          entryStartMs = now;
          entryPending = 0;
        }
        drawOrbsView(titles, selectedTitleIdx, flowOffset, visualFocus,
                     scrollFast.active, libraryViewEntryProgress(entryView, view, entryStartMs, entryDurationMs, now),
                     now, nextViewLabel);
        optionsLibrary.flow=flowOffset; optionsLibrary.visualFocus=visualFocus;
        optionsLibrary.fast=scrollFast.active; optionsLibrary.now=now;
        optionsLibrary.entry=libraryViewEntryProgress(entryView,view,entryStartMs,entryDurationMs,now);
      }
    } else {
      int favoritesEmpty = favoritesOnly && titles->total == 0;
      const uint32_t frameNowMs = uiNowMs();
      const int coverPending = classicArtRequestedIdx == selectedTitleIdx;
      int listEntryProgress = 1000;
      if (classicEntryListSlideActive) {
        const uint32_t elapsed = lunaAnimationElapsed(LUNA_ANIM_VIEW_CHANGE,frameNowMs - classicEntryListSlideStartMs);
        if (elapsed >= classicEntryListSlideDurationMs)
          classicEntryListSlideActive = 0;
        else
          listEntryProgress = lunaNavEase(
              (int)(elapsed * 1000U / classicEntryListSlideDurationMs));
      }
      optionsLibrary.artTarget=classicDisplayedArtTarget;
      optionsLibrary.cover=(classicDisplayedCoverAvailable && !favoritesEmpty) ? coverTexture : NULL;
      optionsLibrary.disc=(classicDisplayedDiscAvailable && !favoritesEmpty) ? discTexture : NULL;
      optionsLibrary.coverPending=coverPending && !favoritesEmpty;
      optionsLibrary.listEntry=listEntryProgress; optionsLibrary.now=frameNowMs;
      drawTitleList(titles, selectedTitleIdx, maxTitlesPerPage,
                    classicDisplayedArtTarget,
                    (classicDisplayedCoverAvailable && !favoritesEmpty) ? coverTexture : NULL,
                    (classicDisplayedDiscAvailable && !favoritesEmpty) ? discTexture : NULL,
                    allFavoriteFlags, favoritesOnly, coverPending && !favoritesEmpty,
                    listEntryProgress,
                    frameNowMs, nextViewLabel);
    }

  library_view_drawn:
#ifdef LUNA_CAMERA_ANIMATIONS
    lunaCameraSceneEnd();
#endif
    gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
    if (!alphabet.open) drawLibraryFooter(titles->total > 0);
    // Leave the right side for Scroll's counter and Orbit's random scan.
    // Collections replaces its filter selector when the game list is on.
    const int leftFavorites = favoritesOnly && (view == UI_VIEW_ORBS || view == UI_VIEW_ORBIT ||
        (view == UI_VIEW_PSBBN && collectionGameListEnabled()));
    const int favoritesLeft = keepoutArea + 8;
    if (leftFavorites)
      uiMenuInkDraw(favoritesLeft,8,gsGlobal->Width/2,7,lunaText("Favorites"),0,LUNA_INK_LABEL,1);
    else if (favoritesOnly && view == UI_VIEW_3D)
      uiMenuInkDraw(20,8,gsGlobal->Width-20,7,lunaText("Favorites"),1,LUNA_INK_LABEL,1);
    gsKit_set_test(gsGlobal, GS_ZTEST_ON);
    uint32_t quickNow = uiNowMs();
    uint32_t quickElapsed = quickNow - quickMenuFrameMs;
    quickMenuFrameMs = quickNow;
    quickElapsed=lunaAnimationElapsed(LUNA_ANIM_DIALOG,quickElapsed);
    int quickStep = quickElapsed >= QUICK_MENU_SLIDE_MS ? 1000 :
                    (int)(quickElapsed * 1000U / QUICK_MENU_SLIDE_MS);
    quickMenuProgress += quickMenu.open ? quickStep : -quickStep;
    if (quickMenuProgress < 0) quickMenuProgress = 0;
    if (quickMenuProgress > 1000) quickMenuProgress = 1000;
    int favoriteIndex = curTarget->idx;
    int quickGlassVisible = quickMenuProgress > 0;
    drawLibraryQuickMenu(quickMenuProgress, view,
                         favoritesOnly, titles->total > 0 && allFavoriteFlags[favoriteIndex],
                         titles->total, curTarget->name, &feedback);
#ifdef LUNA_ENABLE_PSXCORE
    if (gameModeToastActive && !alphabet.open) {
      if ((uint32_t)(quickNow - gameModeToastStartMs) < GAME_MODE_TOAST_MS) {
        drawGameModeToast(leftFavorites ? favoritesLeft + uiMenuInkWidth(lunaText("Favorites"),gsGlobal->Width/2-favoritesLeft) + 16
                                        : keepoutArea);
        quickGlassVisible = 1;
      } else
        gameModeToastActive = 0;
    }
#endif
    if (!quickGlassVisible) uiCubeQuickMenuGlassClose();
    if (alphabet.open) drawLibraryAlphabet(&alphabet, titles);
    if (!alphabet.open && quickMenuMessage != NULL && (int32_t)(quickMenuMessageUntil - quickNow) > 0) {
      gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
      gsKit_prim_sprite(gsGlobal, 20, headerHeight, gsGlobal->Width - 20,
                        headerHeight + getFontLineHeight() + 12, 0, ColorPanel);
      drawTextWindow(28, headerHeight + 6, gsGlobal->Width - 28, 0, 0,
                     ErrorTextColor, ALIGN_HCENTER, quickMenuMessage);
      gsKit_set_test(gsGlobal, GS_ZTEST_ON);
    }
    // Fill Collection's cached window after navigation has been quiet briefly.
    // Orbit owns the shared PSBBN slots, so it cannot prewarm Collection.
    if (titles->total > 0 &&
        (uint32_t)(uiNowMs() - collectionPreloadIdleSinceMs) >= COLLECTION_PRELOAD_IDLE_MS &&
        ((view == UI_VIEW_CLASSIC && !classicNavHeld && classicArtRequestedIdx < 0) ||
         (view == UI_VIEW_ORBS && !scrollFast.active))) {
      if (psbbnCoverBaseIdx != selectedTitleIdx)
        refreshCollectionCovers(titles, selectedTitleIdx, psbbnCoverBaseIdx);
      psbbnCoverBaseIdx = selectedTitleIdx;
      serviceCollectionCovers(titles, selectedTitleIdx);
    }
    if (libraryReturnFadeStartMs != 0) {
      uint32_t fadeElapsed = lunaAnimationElapsed(LUNA_ANIM_VIEW_CHANGE,uiNowMs() - libraryReturnFadeStartMs);
      if (fadeElapsed >= LIBRARY_RETURN_FADE_MS) {
        libraryReturnFadeStartMs = 0;
      } else {
        int alpha = (int)((LIBRARY_RETURN_FADE_MS - fadeElapsed) * 0x80 /
                          LIBRARY_RETURN_FADE_MS);
        gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
        gsGlobal->PrimAlphaEnable = alpha >= 0x80 ? GS_SETTING_OFF : GS_SETTING_ON;
        gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
        gsKit_prim_sprite(gsGlobal, 0, 0, gsGlobal->Width, gsGlobal->Height,
                          0, GS_SETREG_RGBA(0, 0, 0, alpha));
        gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
        gsKit_set_test(gsGlobal, GS_ZTEST_ON);
      }
    }
    gsKit_queue_exec(gsGlobal);
    gsKit_finish();
    gsKit_sync_flip(gsGlobal);
    if (view == UI_VIEW_CLASSIC)
      classicEntryFirstFramePending = 0;
    if (lunaNavIsCollection(view) && psbbnAnimationTargetIdx >= 0 &&
        psbbnAnimationElapsedFrames <
            lunaNavDurationFrames(psbbnAnimationDuration,
                                  gsGlobal->Mode == GS_MODE_PAL ? 50 : 60))
      psbbnAnimationElapsedFrames++;
    usleep(view == UI_VIEW_CLASSIC && classicArtSubmittedIdx >= 0 ? 3000 : 1000);

    // Keep rendering after options close, while ignoring the Triangle press
    // that closed them until the button is released.
    input = pollInput();
    // A control held during boot is not a fresh library action. Keep consuming
    // it through the restored Collection reveal, then wait for neutral input.
    int libraryEntryReady = !entryPending &&
        libraryViewEntryProgress(entryView, view, entryStartMs, entryDurationMs, uiNowMs()) == 1000;
    const uint32_t inputTime = uiNowMs();
    if (input || !libraryEntryReady || quickMenu.captured || alphabet.open || caseViewSwitchPending ||
        classicArtRequestedIdx >= 0 || libraryArtLoading()) {
      rocketCacheIdleSinceMs = inputTime;
      rocketFavoritesPause();
    } else if (inputTime - firstLibraryMs >= ROCKET_CACHE_STARTUP_MS &&
               inputTime - rocketCacheIdleSinceMs >= 350) {
      rocketFavoritesService(inputTime);
    }
    if (lunaNavEntryInputBlocked(&startupInputPending, libraryEntryReady, input != 0)) {
      circleButtonHeld = (input & PAD_CIRCLE) != 0;
      quickPreviousInput = input;
      prevInput = 0;
      continue;
    }
    if (input & (PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN | LIBRARY_PAGE_BUTTONS))
      collectionPreloadIdleSinceMs = uiNowMs();
    int transitionCircleHeld = (input & PAD_CIRCLE) != 0;
    int finishCaseViewSwitch = caseViewSwitchPending && caseGridExitFinished(uiNowMs());
    if (caseViewSwitchPending) {
      // Render the outgoing shelf on the normal frame loop. Keep polling so
      // a held Circle cannot immediately skip the destination view.
      circleButtonHeld = transitionCircleHeld;
      quickPreviousInput = input;
      prevInput = 0;
      if (!finishCaseViewSwitch)
        continue;
      input = 0;
    }
    int quickAction = -1;
    int quickWasCaptured = quickMenu.captured;
    int quickWasOpen = quickMenu.open;
    int quickPressed = input & ~quickPreviousInput;
    const int directions=PAD_LEFT|PAD_RIGHT|PAD_UP|PAD_DOWN|LIBRARY_PAGE_BUTTONS;
    libraryFocusRepeat=!quickMenu.captured && !alphabet.open && !alphabet.waitRelease &&
        (input&directions)!=0 && (input&directions)==(quickPreviousInput&directions);
    quickPreviousInput = input;
    if (alphabet.waitRelease) {
      if (!input) alphabet.waitRelease = 0;
      continue;
    }
    if (alphabet.open) {
      int destination = alphabetInput(&alphabet, input, quickPressed, inputTime);
      if (destination >= 0 && destination != selectedTitleIdx) {
        if (view == UI_VIEW_3D) setCaseGridPageDirection(destination > selectedTitleIdx ? 1 : -1);
        // Let the active view load just its new window. In List the target
        // comparison on the next frame also schedules the correct cover.
        selectedTitleIdx = destination;
        psbbnAnimationTargetIdx = -1;
        psbbnOutgoingTitleIdx = -1;
        psbbnAnimationStartOffset = 0;
        collectionPreloadIdleSinceMs = inputTime;
      }
      continue;
    }
    const int openAlphabet = (quickPressed & LIBRARY_ALPHABET_BUTTON) &&
        !(input & LIBRARY_QUICK_BUTTON) && !quickMenu.captured && !quickMenu.open &&
        !finishCaseViewSwitch && !forceViewSwitch && libraryEntryReady && titles->total > 0;
    int quickShortcut = (quickPressed & PAD_CROSS) ? QUICK_SHOW_FAVORITES :
                        (quickPressed & PAD_CIRCLE) ? QUICK_TOGGLE_FAVORITE :
                        (quickPressed & PAD_TRIANGLE) ? QUICK_OPTIONS :
#ifdef LUNA_ENABLE_PSXCORE
                        (quickPressed & PAD_L3) ? QUICK_SWITCH_GAMES :
#endif
                        (quickPressed & PAD_SQUARE) ? QUICK_GENRES :
                        (view == UI_VIEW_ORBIT && (quickPressed & PAD_R3)) ? QUICK_RANDOM : -1;
    quickAction = lunaQuickMenuUpdate(&quickMenu, (input & LIBRARY_QUICK_BUTTON) != 0,
                                     input != 0, libraryQuickActionCount(view),
                                     quickShortcut, uiNowMs());
    if(!quickWasOpen && quickMenu.open)feedback=(QuickFeedback){.action=-1};
    if(quickAction>=0)feedback=(QuickFeedback){.action=quickAction};
    if (openAlphabet || (!quickWasOpen && (quickMenu.open || quickAction >= 0))) {
      // Freeze the visible title, including during a scan or cover glide.
      if (titles->total > 0 && lunaNavIsCollection(view) && collectionVisualTitleIdx >= 0)
        selectedTitleIdx = collectionVisualTitleIdx;
      else if (titles->total > 0 && view == UI_VIEW_ORBIT && orbitVisibleTitleIndex() >= 0)
        selectedTitleIdx = orbitVisibleTitleIndex();
      else if (titles->total > 0 && view == UI_VIEW_ORBS && orbsVisualTitleIdx >= 0)
        selectedTitleIdx = orbsVisualTitleIdx;
      else if (titles->total > 0 && view == UI_VIEW_3D && caseGridVisibleTitleIndex() >= 0)
        selectedTitleIdx = caseGridVisibleTitleIndex();
      if (titles->total > 0)
        curTarget = getTargetByIdx(titles, selectedTitleIdx);
      psbbnAnimationTargetIdx = -1;
      psbbnAnimationStartOffset = 0;
      psbbnOutgoingTitleIdx = -1;
      collectionScan = (LunaCollectionScan){0};
      scrollFast = (LunaScrollFast){0};
      orbitRandomActive = 0;
      classicNavHeld = 0;
      classicRepeat = (LunaNavRepeatState){0};
    }
    if (openAlphabet) {
      alphabetOpen(&alphabet, titles, selectedTitleIdx);
      quickMenuProgress = 0;
      prevInput = frameCount = circleButtonHeld = optionsTriangleHeld = 0;
      favoriteButtonHeld = favoritesTabButtonHeld = orbitRandomButtonHeld = 0;
      continue;
    }
    if (quickMenu.captured || quickWasCaptured) {
      prevInput = 0;
      frameCount = 0;
      circleButtonHeld = 0;
      // Wait for all chord buttons to be released before handing control
      // to Options, so the same press cannot edit that screen.
      if (quickAction == QUICK_OPTIONS || quickAction == QUICK_GENRES) {
        quickDeferredAction = quickAction;
        continue;
      }
      if (!quickMenu.captured && quickDeferredAction >= 0) {
        quickAction = quickDeferredAction;
        quickDeferredAction = -1;
      }
      if (quickAction < 0)
        continue;
      if (quickAction != QUICK_SHOW_FAVORITES && quickAction != QUICK_GENRES &&
#ifdef LUNA_ENABLE_PSXCORE
          quickAction != QUICK_SWITCH_GAMES &&
#endif
          titles->total == 0)
        continue;
      input = quickAction == QUICK_SHOW_FAVORITES ? PAD_SELECT :
              quickAction == QUICK_OPTIONS ? PAD_TRIANGLE :
#ifdef LUNA_ENABLE_PSXCORE
              quickAction == QUICK_SWITCH_GAMES ? PAD_L3 :
#endif
              quickAction == QUICK_RANDOM ? PAD_SQUARE : 0;
      favoriteButtonHeld = 0;
      orbitRandomButtonHeld = 0;
    }
    if (titles->total == 0)
      input &= PAD_SELECT | PAD_CIRCLE | PAD_START | PAD_L3;
    if (!(quickPressed & PAD_L3)) input &= ~PAD_L3;
    // Manual Collection entry must finish loading and revealing before Circle
    // can advance again. Presses during entry are consumed, never deferred.
    int circleEntryBlocked = lunaNavEntryInputBlocked(&collectionCirclePending,
        libraryEntryReady, (input & PAD_CIRCLE) != 0);
    int circlePressed = (input & PAD_CIRCLE) && !circleButtonHeld && !circleEntryBlocked;
    circleButtonHeld = (input & PAD_CIRCLE) != 0;
    if (finishCaseViewSwitch)
      circleButtonHeld = transitionCircleHeld;
    if (!circlePressed)
      input &= ~PAD_CIRCLE;
    if (optionsTriangleHeld) {
      if (input & PAD_TRIANGLE)
        input &= ~PAD_TRIANGLE;
      else
        optionsTriangleHeld = 0;
    }

    if ((input & PAD_SQUARE) == 0) {
      orbitRandomButtonHeld = 0;
      favoriteButtonHeld = 0;
    }
    if ((input & PAD_SELECT) == 0)
      favoritesTabButtonHeld = 0;

    int scrollFastStep = 0;
    if (view == UI_VIEW_ORBS) {
      int direction = 0;
      if (input & (PAD_LEFT | PAD_UP))
        direction = -1;
      else if (input & (PAD_RIGHT | PAD_DOWN))
        direction = 1;
      scrollFastStep = lunaScrollFastUpdate(&scrollFast, direction, uiNowMs());
    }

    if (forceViewSwitch) {
      // Reuse the normal view transition after disabling the active view.
      input = PAD_CIRCLE;
      prevInput = 0;
      frameCount = 0;
      forceViewSwitch = 0;
    }

    if (lunaNavIsCollection(view) || view == UI_VIEW_ORBIT || view == UI_VIEW_ORBS) {
      // Held directions repeat with rendered frames, using the original cadence.
      frameCount = (frameCount + 1) % ((gsGlobal->Mode == GS_MODE_PAL) ? PSBBN_REPEAT_FRAMES_PAL : PSBBN_REPEAT_FRAMES_NTSC);
    } else if (gsGlobal->Mode == GS_MODE_PAL) {
      frameCount = (frameCount + 1) % 8; // Preserve Classic's established repeat cadence.
    } else {
      frameCount = (frameCount + 1) % 10;
    }

    if (lunaNavIsCollection(view) || view == UI_VIEW_ORBIT) {
      const int rawInput = input;
      const int actionButtons = PAD_CROSS | PAD_TRIANGLE | PAD_CIRCLE | PAD_SELECT | PAD_START;
      int scanDirection = 0;
      if (view == UI_VIEW_ORBIT && (rawInput & LIBRARY_PAGE_BUTTONS))
        orbitRandomActive = 0;
      if (!(rawInput & actionButtons)) {
        int left = (rawInput & LIBRARY_PREV_BUTTON) != 0;
        int right = (rawInput & LIBRARY_NEXT_BUTTON) != 0;
        scanDirection = right == left ? 0 : (right ? 1 : -1);
      }
      int scanStep = lunaCollectionScanUpdate(&collectionScan, scanDirection, uiNowMs(),
                                             view == UI_VIEW_ORBIT ? ORBIT_RANDOM_STEP_MS : COLLECTION_SCAN_STEP_MS);
      input = rawInput & ~LIBRARY_PAGE_BUTTONS;
      if (scanDirection)
        input &= ~(PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN);
      if (scanStep) {
        if (titles->total > 1) {
          selectedTitleIdx = lunaNavWrap(titles->total, selectedTitleIdx + scanStep);
        }
      }
    }

    if (view == UI_VIEW_CLASSIC) {
      const int rawInput = input;
      const int navButtons = PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN;
      int direction = 0;
      int navInput = 0;
      if (rawInput & (PAD_LEFT | PAD_UP)) {
        direction = -1;
        navInput = (rawInput & PAD_UP) ? PAD_UP : PAD_LEFT;
      } else if (rawInput & (PAD_RIGHT | PAD_DOWN)) {
        direction = 1;
        navInput = (rawInput & PAD_DOWN) ? PAD_DOWN : PAD_RIGHT;
      }
      classicNavHeld = direction != 0;
      input = rawInput & ~prevInput & ~navButtons;
      if (lunaNavRepeatStep(&classicRepeat, direction, uiNowMs(),
                            CLASSIC_REPEAT_DELAY_MS, CLASSIC_REPEAT_INTERVAL_MS))
        input |= navInput;
      prevInput = rawInput;
      if (!input && quickAction < 0)
        continue;
    } else if (view == UI_VIEW_ORBS && scrollFast.active) {
      flowFreshTap = 0;
      const int rawInput = input;
      const int navButtons = PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN;
      input = (rawInput & ~navButtons) & ~(prevInput & ~navButtons);
      if (scrollFastStep)
        input |= scrollFastStep < 0 ? PAD_UP : PAD_DOWN;
      prevInput = rawInput;
      frameCount = 0;
      if (!input && quickAction < 0)
        continue;
    } else {
      if (frameCount && (input == prevInput) && quickAction < 0)
        continue;
      const int flowDirections = PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN;
      flowFreshTap = (lunaNavIsCollection(view) || view == UI_VIEW_ORBIT ||
                            view == UI_VIEW_ORBS) &&
          (input & flowDirections) != 0 &&
          (input & flowDirections) != (prevInput & flowDirections);
      frameCount = 0;
      prevInput = input;
    }

    // Actions use the visible 3D shelf while another page is sweeping out.
    if (titles->total > 0 && view == UI_VIEW_3D && caseGridVisibleTitleIndex() >= 0 &&
        (input & (PAD_CROSS | PAD_TRIANGLE | PAD_CIRCLE | PAD_START | PAD_SELECT))) {
      selectedTitleIdx = caseGridVisibleTitleIndex();
      curTarget = getTargetByIdx(titles, selectedTitleIdx);
    }

    // Actions use the logo at the fixed Orbs marker even when the next
    // queued selection has not finished gliding into place.
    if (titles->total > 0 && view == UI_VIEW_ORBS && orbsVisualTitleIdx >= 0 &&
        (input & (PAD_CROSS | PAD_TRIANGLE | PAD_CIRCLE | PAD_START))) {
      selectedTitleIdx = orbsVisualTitleIdx;
      curTarget = getTargetByIdx(titles, selectedTitleIdx);
      psbbnAnimationTargetIdx = -1;
      psbbnOutgoingTitleIdx = -1;
      psbbnAnimationStartOffset = 0;
    }

    // Any deliberate input interrupts an in-progress random scan and resumes
    // normal manual control immediately. Square below starts a fresh scan.
    if (view == UI_VIEW_ORBIT && orbitRandomActive && (input & ~PAD_SQUARE) != 0)
      orbitRandomActive = 0;

    collectionActionCoverIdx = PSBBN_COVER_CACHE_FOCUS;
    if (titles->total > 0 && lunaNavIsCollection(view) &&
        psbbnAnimationDuration == COLLECTION_SCAN_STEP_MS &&
        (input & (PAD_CROSS | PAD_TRIANGLE | PAD_CIRCLE | PAD_SELECT | PAD_START)) &&
        collectionVisualTitleIdx >= 0) {
      selectedTitleIdx = collectionVisualTitleIdx;
      curTarget = getTargetByIdx(titles, selectedTitleIdx);
      collectionActionCoverIdx = collectionVisualCoverIdx;
      psbbnAnimationTargetIdx = -1;
      psbbnOutgoingTitleIdx = -1;
      psbbnAnimationStartOffset = 0;
      psbbnAnimationDuration = PSBBN_ANIMATION_DURATION_MS;
    }

    UILibraryView previousView = view;
#ifdef LUNA_CAMERA_ANIMATIONS
    if (input & (PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN | LIBRARY_PAGE_BUTTONS |
                 PAD_CROSS | PAD_TRIANGLE | PAD_START | PAD_SELECT | LIBRARY_QUICK_BUTTON))
      lunaCameraViewCancel();
#endif
    int wasCollectionFavorites = 0;
#ifdef LUNA_CAMERA_ANIMATIONS
    if (input & (PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN | LIBRARY_PAGE_BUTTONS |
                 PAD_CROSS | PAD_TRIANGLE | PAD_START | PAD_SELECT | LIBRARY_QUICK_BUTTON | PAD_SQUARE))
      lunaCameraChannelCancel();

#endif
    int libraryListChanged = 0;
    int collectionFavoritesChanged = 0;
    if (quickAction == QUICK_GENRES) {
      if(!genresLoaded) {
        int error=lunaGenresLoad(allTitles);
        if(error) {
          quickMenuMessage=lunaText("Some genre settings could not be read. Check the game drive.");
          quickMenuMessageUntil=uiNowMs()+4000;
        }
        genresLoaded=1;
      }
      uiCubePanelGlassClose();
      cancelClassicArt();
      releaseClassicArtVRAM();
      releasePSBBNCovers();
      releaseOrbsArt();
      releaseGridCovers();
      for(;;) {
        Target *launchTarget=NULL;
        int action=uiGenresLoop(allTitles,curTarget,libraryPlatformFilter,
            favoritesOnly?allFavoriteFlags:NULL,&genreBrowser,&launchTarget);
        if(action!=LUNA_GENRE_BROWSER_LAUNCH || !launchTarget)break;
        if(uiLaunchTitleWithCheats(launchTarget,NULL,NULL)!=0)return -1;
        // A failed preflight reopens the same genre and selected game.
      }
      // Genres uses its own view, so the library list and selection are still current.
      while (pollInput() & (LIBRARY_RETURN_BUTTONS | PAD_SQUARE)) usleep(1000);
      input=0;prevInput=0;quickPreviousInput=0;
      quickMenuProgress=0;quickMenu=(LunaQuickMenu){0};
      libraryListChanged=1;
      goto restart_library_view;
    }
#ifdef LUNA_ENABLE_PSXCORE
    if (input & PAD_L3) {
      libraryPlatformFilter = (TargetFilter)((libraryPlatformFilter + 1) % 3);
      if (saveLastGameMode(curTarget, libraryPlatformFilter)) {
        quickMenuMessage = lunaText("Could not save platform filter");
        quickMenuMessageUntil = uiNowMs() + 3000;
      }
      gameModeToastActive = 1;
      gameModeToastStartMs = uiNowMs();
      libraryListChanged = 1;
    } else
#endif
    if ((input & PAD_SELECT) && (!favoritesTabButtonHeld || quickAction == QUICK_SHOW_FAVORITES)) {
      favoritesTabButtonHeld = 1;
      favoritesOnly = !favoritesOnly;
      libraryListChanged = 1;
      collectionFavoritesChanged = lunaNavIsCollection(view);
    }
    if (libraryListChanged) {
      filterTargetView(titles, allTitles, libraryPlatformFilter,
                       favoritesOnly ? allFavoriteFlags : NULL);
      selectedTitleIdx = targetViewIndex(titles, curTarget);
      if (selectedTitleIdx < 0) {
        selectedTitleIdx = 0;
        if (titles->total) curTarget = titles->first;
      }
      goto restart_library_view;
    } else if ((input & PAD_CROSS) && titles->total > 0) {
      // Preserve the library if cheat preflight fails before handing off.
      if (uiLaunchTitleWithCheats(curTarget, NULL, NULL) == 0)
        continue;
      // Something went wrong, main loop must exit immediately
      return -1;
    } else if ((input & PAD_CIRCLE) || finishCaseViewSwitch) {
      wasCollectionFavorites = favoritesOnly;
      if (!finishCaseViewSwitch && view == UI_VIEW_3D &&
          lunaNavNextView(view, enabledViews) != view && titles->total > 0) {
        beginCaseGridExit(uiNowMs());
        caseViewSwitchPending = 1;
        continue;
      }
      caseViewSwitchPending = 0;
      view = lunaNavNextView(view, enabledViews);
      if (view == previousView)
        continue;
      ++libraryFocusGeneration;
    restart_library_view:
#ifdef LUNA_CAMERA_ANIMATIONS
      if (!libraryListChanged && previousView == UI_VIEW_PSBBN &&
          view == UI_VIEW_ORBIT && titles->total > 0 && !lunaCameraViewActive() &&
          lunaCameraCollectionHasFrame(curTarget->idx))
        lunaCameraChannelStart(curTarget->idx);
      else
        lunaCameraChannelCancel();
      if (!libraryListChanged && previousView == UI_VIEW_CLASSIC &&
          view == UI_VIEW_PSBBN && titles->total > 0 &&
          classicDisplayedArtTarget == curTarget && classicDisplayedCoverAvailable) {
        float sourceCoverRect[4];
        lunaCameraClassicBounds(sourceCoverRect);
        lunaCameraViewStart(coverTexture, curTarget->idx, sourceCoverRect);
      } else {
        lunaCameraViewCancel();
      }
#endif
      setCollectionArtForeground(lunaNavIsCollection(view));
      collectionPreloadIdleSinceMs = uiNowMs();
      // Collections and Orbit handle the shared cache in the view cleanup below.
      if (libraryListChanged && !lunaNavIsCollection(previousView) &&
          previousView != UI_VIEW_ORBIT)
        releasePSBBNCovers();
      entryView = (int)view;
      entryDurationMs = previousView == UI_VIEW_3D && view != previousView
          ? CASE_VIEW_HANDOFF_MS : LIBRARY_VIEW_ENTRY_MS;
      entryPending = view != UI_VIEW_CLASSIC && titles->total > 0;
      collectionFavoritesEntry = collectionFavoritesChanged;
      collectionEntryFade = -1;
#ifdef LUNA_CAMERA_ANIMATIONS
      /* List uses the edge-on artwork turn, without another entry reveal. */
      collectionFromList = LUNA_CAMERA_LIST_TURN && !libraryListChanged && previousView == UI_VIEW_CLASSIC &&
                           view == UI_VIEW_PSBBN;
      if (collectionFromList)
        collectionEntryFade = 0;
#endif
      collectionCirclePending = lunaNavIsCollection(view) && titles->total > 0;
      classicEntryFirstFramePending = view == UI_VIEW_CLASSIC &&
                                      previousView != UI_VIEW_CLASSIC;
      classicEntryListSlideActive = view == UI_VIEW_CLASSIC &&
                                    previousView != UI_VIEW_CLASSIC && titles->total > 0;
      classicEntryListSlideStartMs = uiNowMs();
      classicEntryListSlideDurationMs = previousView == UI_VIEW_3D
          ? CASE_VIEW_HANDOFF_MS : CLASSIC_LIST_ENTRY_SLIDE_MS;
      if (previousView == UI_VIEW_CLASSIC || libraryListChanged ||
          (view != UI_VIEW_CLASSIC && !lunaNavIsCollection(view) && view != UI_VIEW_ORBIT)) {
        cancelClassicArt();
        classicPrefetchCandidate = NULL;
        classicPrefetchSubmitted = NULL;
      }
      classicArtRequestedIdx = -1;
      classicArtSubmittedIdx = -1;
      classicDisplayedArtTarget = NULL;
      if (view == UI_VIEW_ORBIT)
        resetAmbientOrbsOrbit(uiNowMs());
      scrollFast = (LunaScrollFast){0};
      collectionScan = (LunaCollectionScan){0};

      if (previousView == UI_VIEW_CLASSIC) {
        releaseClassicArtVRAM();
        isCoverUninitialized = 1;
        isDiscUninitialized = 1;
        classicDisplayedCoverAvailable = 0;
        classicDisplayedDiscAvailable = 0;
      } else if (collectionFavoritesChanged) {
        remapCollectionCovers(titles, selectedTitleIdx);
      } else if (lunaNavIsCollection(previousView) || previousView == UI_VIEW_ORBIT) {
        if (lunaNavIsCollection(previousView) && lunaNavIsCollection(view) && !libraryListChanged) {
          // The two renderers share decoded artwork and GPU residency.
        } else if (previousView == UI_VIEW_ORBIT && lunaNavIsCollection(view))
          adoptOrbitCoversForCollection();
        else if (lunaNavIsCollection(previousView) && view == UI_VIEW_ORBIT &&
                 !libraryListChanged)
          adoptCollectionCoversForOrbit();
        else if (previousView == UI_VIEW_ORBIT || view == UI_VIEW_ORBIT || wasCollectionFavorites || libraryListChanged)
          releasePSBBNCovers();
        else
          suspendCollectionCovers();
      } else if (previousView == UI_VIEW_ORBS) {
        releaseOrbsArt();
      } else if (previousView == UI_VIEW_3D) {
        closeGridArt();
      }
      if (view == UI_VIEW_3D)
        resetCaseGrid();

      if (view == UI_VIEW_ORBIT && !lunaNavIsCollection(previousView) &&
          previousView != UI_VIEW_ORBIT)
        releasePSBBNCovers();

      if (collectionFavoritesChanged)
        psbbnCoverBaseIdx = titles->total > 0 ? selectedTitleIdx : -1;
      else if ((previousView == UI_VIEW_ORBIT && !lunaNavIsCollection(view)) ||
               (view == UI_VIEW_ORBIT && !lunaNavIsCollection(previousView)) ||
               (wasCollectionFavorites && !lunaNavIsCollection(view) && view != UI_VIEW_ORBIT) ||
               libraryListChanged)
        psbbnCoverBaseIdx = -1;
      psbbnAnimationTargetIdx = -1;
      collectionVisualTitleIdx = -1;
      orbsVisualTitleIdx = -1;
      psbbnOutgoingTitleIdx = -1;
      psbbnAnimationStartOffset = 0;
      psbbnAnimationDuration = PSBBN_ANIMATION_DURATION_MS;
      orbitRandomActive = 0;
      orbitRandomTargetIdx = -1;
      orbitRandomButtonHeld = 0;
      if (view == UI_VIEW_CLASSIC && titles->total > 0) {
        isCoverUninitialized = 1;
        isDiscUninitialized = 1;
        classicDisplayedCoverAvailable = 0;
        classicDisplayedDiscAvailable = 0;
        classicArtRequestedIdx = selectedTitleIdx;
        // Start decoding on entry; requestClassicArt keeps a matching prefetch.
        if (requestClassicArt(curTarget->device, curTarget->id) == 0)
          classicArtSubmittedIdx = selectedTitleIdx;
        classicNavHeld = 0;
        classicRepeat.direction = 0;
      }
    } else if ((quickAction == QUICK_TOGGLE_FAVORITE || (view == UI_VIEW_CLASSIC && (input & PAD_SQUARE))) &&
               !favoriteButtonHeld && titles->total > 0) {
      int originalIndex = curTarget->idx;
      int wasFavorite = allFavoriteFlags[originalIndex] != 0;
      Target *originalTarget = getTargetByIdx(allTitles, originalIndex);
      favoriteButtonHeld = 1;
      allFavoriteFlags[originalIndex] = !wasFavorite;
      int saveResult = setFavoriteTarget(favoriteTitles, originalTarget, !wasFavorite);
      if (!saveResult)
        saveResult = saveFavoriteFlags(allTitles, allFavoriteFlags,
                                       (size_t)allTitles->total, originalTarget);
      if (saveResult < 0) {
        allFavoriteFlags[originalIndex] = wasFavorite;
        // Capacity is reserved at startup, so rollback cannot allocate or fail.
        setFavoriteTarget(favoriteTitles, originalTarget, wasFavorite);
        quickMenuMessage = saveResult == -EAGAIN ? lunaText("Favorites unverified. Check after restart.") :
                                                  lunaText("Could not save favorites");
        quickMenuMessageUntil = uiNowMs() + 2500;
      } else {
        int syncPending = rocketFavoritesQueue(favoriteTitles, 1);
        if (saveResult == FAVORITES_STAGED)
          quickMenuMessage = syncPending ? lunaText("Favorites in temporary file. ROCKET sync pending.") :
                                           lunaText("Favorites saved to temporary file.");
        else if (syncPending)
          quickMenuMessage = lunaText("Favorites saved. ROCKET sync pending.");
        else
          quickMenuMessage = NULL;
        if (quickMenuMessage) quickMenuMessageUntil = uiNowMs() + 2500;
        if (favoritesOnly) {
          filterTargetView(titles, allTitles, libraryPlatformFilter, allFavoriteFlags);
          if (selectedTitleIdx >= titles->total)
            selectedTitleIdx = titles->total > 0 ? titles->total - 1 : 0;
          curTarget = titles->total > 0 ? getTargetByIdx(titles, selectedTitleIdx) : originalTarget;
          libraryListChanged = 1;
          goto restart_library_view;
        }
      }
    } else if (view == UI_VIEW_ORBIT && (input & PAD_SQUARE) && !orbitRandomButtonHeld) {
      // Pick a different destination every time, then let the adjacent-step
      // scanner reach it without forcing a ten-PNG cache rebuild in one frame.
      if (titles->total > 1) {
        uint32_t randomSeed = uiNowMs() ^ ((uint32_t)(selectedTitleIdx + 1) * 2654435761U);
        orbitRandomTargetIdx = lunaNavRandomTarget(titles->total, selectedTitleIdx, randomSeed);
        orbitRandomDirection = lunaNavDirection(titles->total, selectedTitleIdx, orbitRandomTargetIdx);
        orbitRandomActive = 1;
        orbitRandomNextStep = uiNowMs();
      }
      orbitRandomButtonHeld = 1;
    } else if (view == UI_VIEW_3D && (input & (PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN))) {
      setCaseGridPageDirection((input & PAD_LEFT) ? -1 : (input & PAD_RIGHT) ? 1 :
                               (input & PAD_UP) ? -1 : 1);
      if (input & PAD_LEFT)
        selectedTitleIdx = lunaNavWrap(titles->total, selectedTitleIdx - 1);
      else if (input & PAD_RIGHT)
        selectedTitleIdx = lunaNavWrap(titles->total, selectedTitleIdx + 1);
      else
        selectedTitleIdx = lunaNavCaseGridVertical(titles->total, selectedTitleIdx,
                                                  input & PAD_UP ? -1 : 1);
    } else if (input & (PAD_LEFT | PAD_UP)) {
      // Point to the previous title
      selectedTitleIdx = lunaNavWrap(titles->total, selectedTitleIdx - 1);
    } else if (input & (PAD_RIGHT | PAD_DOWN)) {
      // Advance to the next title
      selectedTitleIdx = lunaNavWrap(titles->total, selectedTitleIdx + 1);
    } else if (input & LIBRARY_NEXT_BUTTON) {
      // Switch to the next page.
      if (view == UI_VIEW_3D) {
        setCaseGridPageDirection(1);
        selectedTitleIdx = lunaNavCaseGridPage(titles->total, selectedTitleIdx, 1);
      } else if (selectedTitleIdx == titles->total - 1) {
        selectedTitleIdx = 0; // Wrap around if the last title is selected
      } else {
        selectedTitleIdx += maxTitlesPerPage;
        if (selectedTitleIdx >= titles->total)
          selectedTitleIdx = titles->total - 1;
      }
    } else if (input & LIBRARY_PREV_BUTTON) {
      // Switch to the previous page.
      if (view == UI_VIEW_3D) {
        setCaseGridPageDirection(-1);
        selectedTitleIdx = lunaNavCaseGridPage(titles->total, selectedTitleIdx, -1);
      } else if (selectedTitleIdx == 0) {
        selectedTitleIdx = titles->total - 1; // Wrap around if the first title is selected
      } else {
        selectedTitleIdx -= maxTitlesPerPage;
        if (selectedTitleIdx < 0)
          selectedTitleIdx = 0;
      }
    } else if ((input & PAD_TRIANGLE) && titles->total > 0) {
      prevInput = 0; // Reset previous input
      // Enter title options screen
      LunaOptionsScene optionsScene={.drawLibrary=drawOptionsLibraryScene,.context=&optionsLibrary};
      if ((res = uiTitleOptionsLoop(curTarget,&optionsScene)) < 0) {
        // Something went wrong, main loop must exit immediately
        rocketFavoritesStop();
        ambientStop();
        freeTargetList(favoriteTitles);
        freeTargetList(platformTitles);
        free(allFavoriteFlags);
        return -1;
      }
      if (view == UI_VIEW_CLASSIC)
        holdClassicDiscRotation(uiNowMs());
      if (res == STORAGE_UI_REFRESH) {
        storageRememberSelection(curTarget, view);
        break;
      }
      // Resume the retained library view and selection directly.
      libraryReturnFadeStartMs = 0;
      if (!(enabledViews & (1U << view)))
        forceViewSwitch = 1;
      // Consume Back before Circle can change the retained library view.
      while (pollInput() & LIBRARY_RETURN_BUTTONS)
        usleep(1000);
      optionsTriangleHeld = 0;
      input = 0;
    } else if (input & PAD_START) {
      uiCubePanelGlassClose();
      uiVmcSetLibrary(allTitles);
      int menuResult = uiMainMenuLoop(1,curTarget);
      uiVmcSetLibrary(NULL);
      if (menuResult == STORAGE_UI_REFRESH || menuResult == LUNA_DISPLAY_UI_REFRESH) {
        storageRememberSelection(curTarget, view);
        res = menuResult;
        break;
      }
      if (menuResult)
        break;
      // Appearance belongs to the Start menu; refresh the library's local
      // copies after it returns without changing the selected game or view.
      LunaAppearance appearance;
      loadAppearance(curTarget,&appearance);
      uiMenuAccentSet((LunaMenuAccent)appearance.menuAccent);
      uiCubeMenuSetAppearance(&appearance.menuCubes);
      classicArtOverlap=appearance.classicOverlap;
      libraryBackground=appearance.background;glassColorSetting=appearance.glassColor;
      fontSetting=appearance.font;ambientEnabled=appearance.ambientSound;
      orbsThemeSetting=appearance.orbsTheme;orbsAppearanceSetting=appearance.orbsAppearance;
      orbsColorSetting=appearance.orbsColor;tailsColorSetting=appearance.tailsColor;
      enabledOrbShapes=appearance.orbShapes;enabledViews=appearance.enabledViews;
      if (!(enabledViews & (1U << view))) forceViewSwitch=1;
      libraryReturnFadeStartMs=uiNowMs();
      // Prevent the menu selection press from acting on a library title.
      while (pollInput() & LIBRARY_RETURN_BUTTONS)
        usleep(1000);
#ifdef LUNA_CAMERA_ANIMATIONS
      lunaCameraMenuReturnStart(uiNowMs());
#endif
      prevInput = 0;
      frameCount = 0;
      input = 0;
    }
  }

exit:
  rocketFavoritesStop();
  uiCubePanelGlassClose();
#ifdef LUNA_CAMERA_ANIMATIONS
  lunaCameraMenuReturnCancel();
  lunaCameraChannelCancel();
  lunaCameraViewCancel();
#endif
  ambientStop();
  closePad();
  if (res == STORAGE_UI_REFRESH) {
    // A scan changes the library and may restart IOP drivers, not the GS.
    // Finish transfers before freeing their source pixels or draw queues.
    gsKit_queue_exec(gsGlobal);
    gsKit_finish();
    dmaKit_wait_fast();
    gsKit_queue_reset(gsGlobal->Os_Queue);
    gsKit_queue_reset(gsGlobal->Per_Queue);
    artCacheShutdown();
    // Drop manager references to released artwork while retaining framebuffers,
    // reserved font VRAM and the menu's decoded resources.
    gsKit_TexManager_init(gsGlobal);
    if (artCacheInit()) {
      closeUI();
      res = -1;
    }
  } else {
    // Leave both display buffers black before releasing the renderer and
    // handing its VRAM to the Browser.
    if (!res && gsGlobal != NULL) {
      for (int buffer = 0; buffer < 2; buffer++) {
        gsKit_clear(gsGlobal, GS_SETREG_RGBA(0, 0, 0, 0x80));
        gsKit_queue_exec(gsGlobal);
        gsKit_finish();
        gsKit_sync_flip(gsGlobal);
      }
    }
    closeUI();
  }
  freeTargetList(favoriteTitles);
  freeTargetList(platformTitles);
  free(allFavoriteFlags);
  lunaGenresClose();
  return res;
}
// Displays Game ID and launches the title
#ifdef LUNA_ENABLE_PSXCORE
static void drawPsxLaunchMessage(const char *message,const char *footer,int progress) {
  gsKit_TexManager_nextFrame(gsGlobal);
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
  drawSharedLibraryBackground(uiNowMs());
  if(progress)libraryStatusLines(gsGlobal->Height/3,message);
  // Keep complete multiline errors and card instructions visible.
  else drawTextWindow(keepoutArea+24,gsGlobal->Height/3,
                 gsGlobal->Width-keepoutArea-24,0,0,HeaderTextColor,ALIGN_HCENTER,message);
  if(footer && footer[0])
    drawPromptTextWindow(keepoutArea+24,gsGlobal->Height-footerHeight-30,
                   gsGlobal->Width-keepoutArea-24,0,0,FooterTextColor,ALIGN_HCENTER,footer);
  gsKit_set_test(gsGlobal,GS_ZTEST_ON);
  gsKit_queue_exec(gsGlobal);gsKit_finish();gsKit_sync_flip(gsGlobal);
}
static int psxPrepareProgress(uint64_t completed,uint64_t total) {
  static uint32_t lastDraw;
  uint32_t now=uiNowMs();
  if(total && completed!=total && now-lastDraw<100)return (readInput()&PAD_TRIANGLE)!=0;
  lastDraw=now;
  char message[128];
  if(total)snprintf(message,sizeof(message),"%s\n%u%% (%u / %u MiB)",
    lunaText("Validating PS1 game..."),(unsigned)(completed*100/total),
    (unsigned)(completed>>20),(unsigned)(total>>20));
  else snprintf(message,sizeof(message),"%s",lunaText("Preparing PS1 game..."));
  drawPsxLaunchMessage(message,lunaText("Press Triangle to cancel"),1);
  return (readInput()&PAD_TRIANGLE)!=0;
}
static void drawPsxDiscDirection(int x,int y,unsigned direction) {
  // Rotate a graphical arrow clockwise: up, right, down, left.
  static const int points[7][2]={{0,-10},{9,-1},{3,-1},{3,10},{-3,10},{-3,-1},{-9,-1}};
  int px[7],py[7];
  for(unsigned i=0;i<7;++i) {
    int dx=points[i][0],dy=points[i][1];
    for(unsigned turn=0;turn<direction;++turn){int next=-dy;dy=dx;dx=next;}
    px[i]=x+13+dx;py[i]=y+13+dy;
  }
  gsKit_prim_triangle(gsGlobal,px[0],py[0],px[1],py[1],px[6],py[6],0,ColorSelectedText);
  gsKit_prim_triangle(gsGlobal,px[2],py[2],px[3],py[3],px[4],py[4],0,ColorSelectedText);
  gsKit_prim_triangle(gsGlobal,px[2],py[2],px[4],py[4],px[5],py[5],0,ColorSelectedText);
}
static void drawPsxSwapHeading(int left,int top,int right,float scale,const char *text) {
  float width=getLineWidth(text);
  if(width*scale>right-left)scale=(right-left)/width;
  drawTextLineScaled(left+(right-left-(int)(width*scale))/2,top,right,0,scale,ColorSelectedText,text);
}
static void drawPsxDiscSwapMessage(const Target *target,int startDisc) {
  int panelLeft=keepoutArea+36,panelRight=gsGlobal->Width-panelLeft;
  int panelTop=headerHeight+12,panelBottom=gsGlobal->Height-28;
  int left=panelLeft+20,right=panelRight-20,top=panelTop+16;
  int line=getFontLineHeight()+12;if(line<34)line=34;
  char text[64];
  gsKit_TexManager_nextFrame(gsGlobal);
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
  drawSharedLibraryBackground(uiNowMs());
  // Use the selected glass tint with a dense fill for readable swap instructions.
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  uiCubePanelGlassDraw(panelLeft,panelTop,panelRight,panelBottom,0,0x78);
  snprintf(text,sizeof(text),"%s %d",lunaText("Start disc"),startDisc+1);
  libraryStatus(left,top,right,text);
  top+=line+2;
  drawPsxSwapHeading(left,top,right,1.1f,lunaText("To swap discs in-game:"));
  top+=line;
  const IconType chord[]={ICON_L2,ICON_R2,ICON_SELECT,ICON_DPAD};
  int selectWidth=(int)getLineWidth("SELECT")+16;
  int plusWidth=(int)getLineWidth("+");
  int chordWidth=3*39+selectWidth+3*(20+plusWidth);
  int x=(gsGlobal->Width-chordWidth)/2;
  for(unsigned i=0;i<4;++i) {
    int width=i==2?selectWidth:39;
    if(i==2) {
      // A labeled button silhouette stays recognizable at television resolution.
      gsKit_prim_sprite(gsGlobal,x,top+5,x+width,top+34,0,ColorSelectedText);
      gsKit_prim_sprite(gsGlobal,x+2,top+7,x+width-2,top+32,0,
        glassPresetColor(0x0A,0x14,0x2A,0x80));
      drawTextWindow(x+4,top+5,x+width-4,top+34,0,ColorSelectedText,ALIGN_CENTER,"SELECT");
    } else drawIconScaled(x,top,0,ColorSelectedText,chord[i],1.5f);
    x+=width;
    if(i<3) {
      drawTextWindow(x+10,top,x+10+plusWidth,top+39,0,ColorSelectedText,ALIGN_VCENTER,"+");
      x+=20+plusWidth;
    }
  }
  top+=49;
  drawPsxSwapHeading(left,top,right,1.05f,lunaText("Hold together, then release."));
  top+=line+4;
  int middle=(left+right)/2;
  for(unsigned i=0;i<target->discs->count;++i) {
    snprintf(text,sizeof(text),"%s %u",lunaText("Disc"),((unsigned)startDisc+i)%target->discs->count+1);
    int slotLeft=(i%2)?middle:left,slotRight=(i%2)?right:middle;
    int x=slotLeft+12;
    int y=top+(int)(i/2)*(line+6);
    gsKit_prim_sprite(gsGlobal,slotLeft+3,y,slotRight-3,y+line,0,
      glassPresetColor(0x0A,0x14,0x2A,0x60));
    drawPsxDiscDirection(x,y+(line-26)/2,i);
    uiMenuInkDraw(x+38,y+(line-getFontLineHeight())/2,slotRight-10,7,text,0,LUNA_INK_LABEL,1);
  }
  const ButtonPrompt actions[]={{ICON_CROSS,lunaText("Launch")},{ICON_TRIANGLE,lunaText("Return")}};
  drawPromptBar(left,panelBottom-48,right,panelBottom-12,0,
    FooterTextColor,(PromptBar){NULL,actions,2});
  gsKit_set_test(gsGlobal,GS_ZTEST_ON);
  gsKit_queue_exec(gsGlobal);gsKit_finish();gsKit_sync_flip(gsGlobal);
}
int uiLaunchPs1Cards(Target *target, const struct LunaPsxVmcSettings *selection,
                     ArgumentList *arguments) {
  char error[192];int createCards=0;
  ArgumentList saved={0};
  if(!arguments) {
    int result=getTitleLaunchArguments(&saved,target);
    if(result) {
      while(saved.first){Argument *next=saved.first->next;free(saved.first->arg);free(saved.first->value);free(saved.first);saved.first=next;}
      for(;;){drawPsxLaunchMessage(lunaText("Could not read PS1 game settings."),lunaText("Press Triangle to return"),0);if(readInput()&PAD_TRIANGLE)return 0;}
    }
    arguments=&saved;
  }
  LunaGameOptions options;lunaGameOptionsRead(&options,arguments);
  int codeValidation=options.ps1CodeValidation,startDisc=options.ps1StartDisc;
  while(saved.first){Argument *next=saved.first->next;free(saved.first->arg);free(saved.first->value);free(saved.first);saved.first=next;}
  if(target->discs && !target->discs->error[0] && startDisc>=0 && (unsigned)startDisc<target->discs->count) {
    for(;;) {
      drawPsxDiscSwapMessage(target,startDisc);
      int input=readInput();if(input&PAD_TRIANGLE)return 0;if(input&PAD_CROSS)break;
    }
  }
  for(;;) {
    if(psxPrepareProgress(0,0))return 0;
    int result=lunaPsxPrepareTitleCards(target,selection,createCards,codeValidation,options.ps1HdtvFix,startDisc<0?4:startDisc,error,sizeof(error),psxPrepareProgress);
    if(!result)lunaPsxExecute();
    for(;;) {
      drawPsxLaunchMessage(error,result==1?NULL:lunaText("Press Triangle to return"),0);
      int input=readInput();
      if(input&PAD_TRIANGLE)return 0;
      if(result==1 && (input&PAD_SQUARE)){createCards=1;break;}
      usleep(1000);
    }
  }
}
#endif

void uiGameLaunchError(const char *error) {
  // Keep input and library resources alive so the user can correct selections.
  int input;
  do {
    gsKit_TexManager_nextFrame(gsGlobal);
    gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
    drawSharedLibraryBackground(uiNowMs());
    drawTextWindow(keepoutArea + 24, gsGlobal->Height / 3,
                   gsGlobal->Width - keepoutArea - 24, 0, 0,
                   ErrorTextColor, ALIGN_HCENTER, error);
    drawPromptTextWindow(keepoutArea + 24, gsGlobal->Height - footerHeight - 30,
                   gsGlobal->Width - keepoutArea - 24, 0, 0,
                   FooterTextColor, ALIGN_HCENTER, lunaText("Press Triangle to return"));
    gsKit_set_test(gsGlobal, GS_ZTEST_ON);
    gsKit_queue_exec(gsGlobal);
    gsKit_finish();
    gsKit_sync_flip(gsGlobal);
    input = readInput();
  } while (!(input & PAD_TRIANGLE));
  while (pollInput() & PAD_TRIANGLE) usleep(1000);
}

int uiLaunchTitleWithCheats(Target *target, ArgumentList *arguments,
                           const LunaCheatSettings *cheats) {
#ifdef LUNA_ENABLE_PSXCORE
  if(target && target->platform==TARGET_PS1)return uiLaunchPs1Cards(target,NULL,arguments);
#endif
  int ownedArguments = arguments == NULL;
  if (ownedArguments) arguments = loadLaunchArgumentLists(target);
  if (!arguments) {
    uiGameLaunchError(lunaText("Cannot read game settings."));
    return 0;
  }
  char error[192], *payload = NULL;
  int result = lunaCheatsPrepareForLaunch(target, cheats, arguments->cheatSettingsAbsent,
                                         &payload, error, sizeof(error));
  if(!result) {
    const char *problem=uiVmcCheckPs2(target,arguments);
    if(problem){snprintf(error,sizeof(error),"%s",lunaText(problem));result=-1;}
  }
  if (!result && !launchTitleArgumentsFit(target, arguments, payload)) {
    snprintf(error, sizeof(error), lunaText("Launch arguments are too large. Reduce selected cheats or custom arguments."));
    result = -1;
  }
  if (result) {
    uiGameLaunchError(error);
    free(payload);
    if (ownedArguments) freeArgumentList(arguments);
    return 0;
  }
  uiPlayLaunchTransition();
  closePad();

  // Keep the black framebuffer resident while Neutrino loads.
  launchTitleWithCheatProgress(target, arguments, payload, uiLaunchHandoffProgress, NULL);
  free(payload);
  if (ownedArguments) freeArgumentList(arguments);

  // Only a failed launch returns here.
  closeUI();
  return -1;
}

// Splash screen functions

struct {
  int32_t doneSema;          // Used to signal UI splash thread to exit
  int32_t newStringSema;     // Used to signal UI splash thread that a new string is ready
  int32_t drawnSema;         // Used to signal that UI splash thread has finished drawing or closed
  char buf[255];             // String buffer. String must be null-terminated
} logBuffer = {};
#define THREAD_STACK_SIZE 0x1000
static uint8_t threadStack[THREAD_STACK_SIZE] __attribute__((aligned(16)));

// Initializes and starts UI splash thread
int startSplashScreen() {
  splashVisibleStartMs = uiNowMs();
  // Use the PS2 ROM's original orb sprites for the boot formation. The
  // library loads its saved appearance after the splash closes.
  (void)setAmbientOrbsAppearance(ORBS_APPEARANCE_PS2_ORIGINAL);
  resetAmbientOrbsSplash(splashVisibleStartMs);
  // Initialize splash semaphores
  ee_sema_t semaphore;
  semaphore.init_count = 0;
  semaphore.max_count = 1;
  semaphore.option = 0;
  logBuffer.drawnSema = CreateSema(&semaphore);
  logBuffer.newStringSema = CreateSema(&semaphore);
  logBuffer.doneSema = CreateSema(&semaphore);

  // Initialize thread
  ee_thread_t thread;
  thread.func = uiSplashThread;
  thread.stack = threadStack;
  thread.stack_size = THREAD_STACK_SIZE;
  thread.gp_reg = &_gp;
  thread.initial_priority = 0x2;
  thread.attr = thread.option = 0;

  // Start thread
  int32_t threadID;
  if ((threadID = CreateThread(&thread)) >= 0) {
    if (StartThread(threadID, NULL) < 0) {
      DeleteThread(threadID);
      threadID = -1;
    }
  }

  return threadID;
}

// Draws loading splash screen in a separate thread
void uiSplashThread() {
  gsKit_mode_switch(gsGlobal, GS_ONESHOT);
  int logStartY = gsGlobal->Height - footerHeight - getFontLineHeight() * 3;

  // Redraw continuously so the formations keep moving between boot
  // messages. The main thread still owns every initialization and scan step.
  while (PollSema(logBuffer.doneSema) != logBuffer.doneSema) {
    if (PollSema(logBuffer.newStringSema) == logBuffer.newStringSema) {
      SignalSema(logBuffer.drawnSema);
    }

    gsKit_TexManager_nextFrame(gsGlobal);
    gsKit_clear(gsGlobal, GS_SETREG_RGBA(0x00, 0x00, 0x00, 0x80));
    const uint32_t elapsed = uiNowMs() - splashVisibleStartMs;
    drawAmbientOrbsSplash(gsGlobal->Width / 2, gsGlobal->Height * 48 / 100,
                          gsGlobal->Width * 31 / 100,
                          gsGlobal->Height * 36 / 100, elapsed, 1);

    // Successful boot stays intentionally minimal. Only surface a fatal error
    // so a failed initialization cannot be mistaken for endless loading.
    if (logBuffer.buf[0] != '\0')
      drawTextWindow(0, logStartY, gsGlobal->Width, gsGlobal->Height - footerHeight, 2, ErrorTextColor, ALIGN_CENTER, logBuffer.buf);

    gsKit_queue_exec(gsGlobal);
    gsKit_finish();
    gsKit_sync_flip(gsGlobal);
    usleep(16000);
  }
  gsKit_queue_reset(gsGlobal->Per_Queue);
  DeleteSema(logBuffer.doneSema);
  DeleteSema(logBuffer.newStringSema);
  SignalSema(logBuffer.drawnSema);
  ExitDeleteThread();
}

// Stops UI splash thread
void stopUISplashThread() {
  SignalSema(logBuffer.doneSema);
  WaitSema(logBuffer.drawnSema);
  DeleteSema(logBuffer.drawnSema);
}

// Displays fatal initialization errors on the splash screen
void uiSplashError(const char *str, ...) {
  va_list args;
  va_start(args, str);

  vsnprintf(logBuffer.buf, 255, str, args);
  va_end(args);

  if (!gsGlobal)
    return;

  SignalSema(logBuffer.newStringSema);
  WaitSema(logBuffer.drawnSema);

  sleep(2);
}
