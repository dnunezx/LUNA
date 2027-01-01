#include "ui/view_state.h"
#include "ui/neo.h"
#include "devices/devices.h"
#include "options.h"
#include <errno.h>
#include <ps2sdkapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char startupViewPath[] = "/startupView.txt";
static const char startupViewTempPath[] = "/startupView.txt.tmp";
static const char lastGameModePath[] = "/lastGameMode.txt";
static const char lastGameModeTempPath[] = "/lastGameMode.txt.tmp";
static const char *const gameModeNames[] = {"all", "ps2", "ps1"};
static const char enabledViewsPath[] = "/enabledViews.txt";
static const char enabledViewsTempPath[] = "/enabledViews.txt.tmp";
static const char classicLayoutPath[] = "/classicLayout.txt";
static const char classicLayoutTempPath[] = "/classicLayout.txt.tmp";
static const char collectionGameListPath[] = "/collectionGameList.txt";
static const char collectionGameListTempPath[] = "/collectionGameList.txt.tmp";
static const char backgroundPath[] = "/background.txt";
static const char backgroundTempPath[] = "/background.txt.tmp";
static const char orbsThemePath[] = "/orbsTheme.txt";
static const char orbsThemeTempPath[] = "/orbsTheme.txt.tmp";
static const char orbShapesPath[] = "/orbShapes.txt";
static const char orbShapesTempPath[] = "/orbShapes.txt.tmp";
static const char orbsAppearancePath[] = "/orbsAppearance.txt";
static const char orbsAppearanceTempPath[] = "/orbsAppearance.txt.tmp";
static const char orbsColorPath[] = "/orbsColor.txt";
static const char orbsColorTempPath[] = "/orbsColor.txt.tmp";
static const char tailsColorPath[] = "/orbsTailColor.txt";
static const char tailsColorTempPath[] = "/orbsTailColor.txt.tmp";
static const char glassColorPath[] = "/glassColor.txt";
static const char glassColorTempPath[] = "/glassColor.txt.tmp";
static const char uiFontPath[] = "/uiFont.txt";
static const char uiFontTempPath[] = "/uiFont.txt.tmp";
static const char ps1CaseStylePath[] = "/ps1CaseStyle.txt";
static const char ps1CaseStyleTempPath[] = "/ps1CaseStyle.txt.tmp";
static const char ambientSoundPath[] = "/ambientSound.txt";
static const char ambientSoundTempPath[] = "/ambientSound.txt.tmp";
static const char *const viewNames[UI_VIEW_ID_LIMIT] = {
    [UI_VIEW_CLASSIC] = "classic", [UI_VIEW_PSBBN] = "collection",
    [UI_VIEW_ORBIT] = "orbit",
    [UI_VIEW_ORBS] = "orbs", [UI_VIEW_3D] = "3d",
    [UI_VIEW_COLLECTION_V2] = "collection-v2"};
static const char *const glassColorNames[GLASS_COLOR_COUNT] = {
    "original", "white-gray", "black", "cyber", "underground", "static-x", "phantom"};
static const char *const uiFontNames[UI_FONT_COUNT] = {
    "dejavu", "psbbn"};
static const char *const orbsColorNames[ORBS_COLOR_COUNT] = {
    "original", "cyan", "violet", "rose", "green", "gold", "white"};

static struct DeviceMapEntry *viewDevice(Target *target) {
  if (target == NULL || target->device == NULL)
    return NULL;
  return target->device->metadev ? target->device->metadev : target->device;
}

static int readViewFile(const char *path, UILibraryView *view) {
  char name[24];
  FILE *file = fopen(path, "rb");
  if (file == NULL)
    return -ENOENT;
  size_t length = fread(name, 1, sizeof(name), file);
  int valid = length > 0 && length < sizeof(name) && !ferror(file);
  if (valid && fgetc(file) != EOF) valid = 0;
  if (fclose(file)) valid = 0;
  if (length && name[length - 1] == '\n') length--;
  if (length && name[length - 1] == '\r') length--;
  if (!valid) return -EINVAL;
  for (int i = UI_VIEW_CLASSIC; i < UI_VIEW_ID_LIMIT; i++) {
    if ((UI_VIEW_ALL_MASK & (1U << i)) && viewNames[i] &&
        length == strlen(viewNames[i]) && !memcmp(name, viewNames[i], length)) {
      *view = (UILibraryView)i;
      return 0;
    }
  }
  return -EINVAL;
}

UILibraryView loadStartupLibraryView(Target *target) {
  struct DeviceMapEntry *device = viewDevice(target);
  char path[PATH_MAX];
  UILibraryView view;

  if (device == NULL || device->mountpoint == NULL)
    return UI_VIEW_CLASSIC;
  // A complete staged file is the latest preference after an interrupted commit.
  if (!buildConfigFilePath(path, sizeof(path), device->mountpoint, startupViewTempPath) &&
      !readViewFile(path, &view)) {
    return view;
  }
  if (!buildConfigFilePath(path, sizeof(path), device->mountpoint, startupViewPath) &&
      !readViewFile(path, &view)) {
    return view;
  }
  return UI_VIEW_CLASSIC;
}

int saveStartupLibraryView(Target *target, UILibraryView view) {
  if (view < UI_VIEW_CLASSIC || view >= UI_VIEW_ID_LIMIT || !viewNames[view] ||
      !(UI_VIEW_ALL_MASK & (1U << view)))
    return -EINVAL;
  return writePreferenceLine(target, startupViewTempPath, startupViewPath, viewNames[view]);
}

TargetFilter loadLastGameMode(Target *target) {
  struct DeviceMapEntry *device = viewDevice(target);
  const char *paths[] = {lastGameModeTempPath, lastGameModePath};
  char path[PATH_MAX], name[24];
  if (device == NULL || device->mountpoint == NULL)
    return TARGET_ALL;
  for (int i = 0; i < 2; i++) {
    if (buildConfigFilePath(path, sizeof(path), device->mountpoint, paths[i]))
      continue;
    FILE *file = fopen(path, "r");
    if (file == NULL) continue;
    int readable = fgets(name, sizeof(name), file) != NULL;
    int bad = ferror(file);
    fclose(file);
    if (!readable || bad) continue;
    size_t length = strcspn(name, "\r\n");
    if (name[length] == '\0') continue;
    name[length] = '\0';
    for (int filter = TARGET_ALL; filter <= TARGET_PS1_ONLY; filter++) {
      if (!strcmp(name, gameModeNames[filter]))
        return (TargetFilter)filter;
    }
  }
  return TARGET_ALL;
}

int saveLastGameMode(Target *target, TargetFilter filter) {
  if (filter < TARGET_ALL || filter > TARGET_PS1_ONLY)
    return -EINVAL;
  return writePreferenceLine(target, lastGameModeTempPath, lastGameModePath, gameModeNames[filter]);
}

static int readLegacyValue(const struct DeviceMapEntry *device, const char *filename,
                           char value[24]) {
  char path[PATH_MAX];
  if (!device || !device->mountpoint ||
      buildConfigFilePath(path, sizeof(path), device->mountpoint, filename))
    return 0;
  FILE *file = fopen(path, "r");
  if (!file) return 0;
  int readable = fgets(value, 24, file) != NULL;
  fclose(file);
  if (readable) value[strcspn(value, "\r\n")] = '\0';
  return readable;
}

static int legacyChoice(const struct DeviceMapEntry *device, const char *temp,
                        const char *primary, const char *const names[], int count, int fallback) {
  const char *paths[] = {temp, primary};
  char value[24];
  for (int i = 0; i < 2; i++) {
    if (!readLegacyValue(device, paths[i], value)) continue;
    for (int n = 0; n < count; n++)
      if (!strcmp(value, names[n])) return n;
  }
  return fallback;
}

static LibraryBackground legacyLibraryBackground(const struct DeviceMapEntry *device) {
  const char *paths[] = {backgroundTempPath, backgroundPath};
  char value[24];
  for (int i = 0; i < 2; i++) {
    if (!readLegacyValue(device, paths[i], value)) continue;
    if (!strcmp(value, "orbs"))
      return LIBRARY_BACKGROUND_ORBS;
    if (!strcmp(value, "red-clouds") || !strcmp(value, "tunnel"))
      return LIBRARY_BACKGROUND_RED_CLOUDS;
    if (!strcmp(value, "system-config"))
      return LIBRARY_BACKGROUND_SYSTEM_CONFIG;
    if (!strcmp(value, "neo"))
      return LIBRARY_BACKGROUND_NEO;
    if (!strcmp(value, "aurora"))
      return LIBRARY_BACKGROUND_AURORA;
    if (!strcmp(value, "ronin"))
      return LIBRARY_BACKGROUND_RONIN;
    if (!strcmp(value, "gridrunner"))
      return LIBRARY_BACKGROUND_STARS;
    if (!strcmp(value, "torch") || !strcmp(value, "ember"))
      return LIBRARY_BACKGROUND_TORCH;
    if (!strcmp(value, "tempest"))
      return LIBRARY_BACKGROUND_TEMPEST;
    if (!strcmp(value, "stars"))
      return LIBRARY_BACKGROUND_STARS;
  }
  return LIBRARY_BACKGROUND_STARS;
}

static uint32_t legacyEnabledOrbShapes(Target *target) {
  struct DeviceMapEntry *device = viewDevice(target);
  const char *paths[] = {orbShapesTempPath, orbShapesPath};
  char path[PATH_MAX], value[32];
  if (device == NULL || device->mountpoint == NULL)
    return ORBS_SHAPES_ALL_MASK;
  for (int i = 0; i < 2; i++) {
    if (buildConfigFilePath(path, sizeof(path), device->mountpoint, paths[i]))
      continue;
    FILE *file = fopen(path, "r");
    if (file == NULL)
      continue;
    int readable = fgets(value, sizeof(value), file) != NULL;
    int complete = readable && (strchr(value, '\n') || feof(file));
    fclose(file);
    if (!complete)
      continue;
    char *end;
    errno = 0;
    unsigned long mask = strtoul(value, &end, 10);
    if (!errno && end != value && mask <= ORBS_SHAPES_ALL_MASK &&
        strspn(end, " \t\r\n") == strlen(end))
      return (uint32_t)mask;
  }
  return ORBS_SHAPES_ALL_MASK;
}

static uint32_t legacyEnabledLibraryViews(Target *target) {
  struct DeviceMapEntry *device = viewDevice(target);
  const char *paths[] = {enabledViewsTempPath, enabledViewsPath};
  char path[PATH_MAX];
  char value[24];

  if (device == NULL || device->mountpoint == NULL)
    return UI_VIEW_DEFAULT_MASK;
  for (int i = 0; i < 2; i++) {
    if (buildConfigFilePath(path, sizeof(path), device->mountpoint, paths[i]))
      continue;
    FILE *file = fopen(path, "r");
    if (file == NULL)
      continue;
    int readable = fgets(value, sizeof(value), file) != NULL;
    fclose(file);
    if (!readable)
      continue;
    char *end;
    unsigned long mask = strtoul(value, &end, 10);
    if ((*end == '\0' || *end == '\r' || *end == '\n') &&
        mask != 0 && (mask & ~((1UL << UI_VIEW_ID_LIMIT) - 1UL)) == 0) {
      mask &= UI_VIEW_ALL_MASK;
      return mask != 0 ? (uint32_t)mask : UI_VIEW_DEFAULT_MASK;
    }
  }
  return UI_VIEW_DEFAULT_MASK;
}

void loadLegacyAppearance(Target *target, LunaAppearance *settings) {
  static const char *const layoutNames[] = {"separate", "overlap"};
  static const char *const switchNames[] = {"off", "on"};
  static const char *const caseNames[] = {"tall", "square"};
  static const char *const orbStyleNames[] = {"luna", "ps2-original"};
  const struct DeviceMapEntry *device = viewDevice(target);

  settings->themeBase = LUNA_THEME_UNSET;
  settings->menuAccent = LUNA_ACCENT_CLASSIC;
  settings->menuCubes = (LunaMenuCubes){.motion = LUNA_CUBE_MOTION_NEXUS};
  settings->neoSpeed = NEO_SPEED_NORMAL;
  settings->neoDensity = NEO_DENSITY_NORMAL;
  settings->neoColor = NEO_COLOR_GREEN;
  settings->spaceSpeed = 4;
  settings->spaceDepth = 2;
  settings->ringColor = 0;
  settings->ringEffectsColor = 0;
  settings->ringOrbInteriorColor = 0;
  settings->background = legacyLibraryBackground(device);
  settings->glassColor = legacyChoice(device, glassColorTempPath, glassColorPath,
                                      glassColorNames, GLASS_COLOR_COUNT, GLASS_COLOR_ORIGINAL);
  settings->font = legacyChoice(device, uiFontTempPath, uiFontPath, uiFontNames, UI_FONT_COUNT,
                                device && device->mountpoint ? UI_FONT_PSBBN : UI_FONT_DEJAVU);
  settings->ambientSound = legacyChoice(device, ambientSoundTempPath, ambientSoundPath,
                                        switchNames, 2, 1);
  settings->enabledViews = legacyEnabledLibraryViews(target);
  settings->classicOverlap = legacyChoice(device, classicLayoutTempPath, classicLayoutPath,
                                          layoutNames, 2, 0);
  settings->collectionGameList = legacyChoice(device, collectionGameListTempPath, collectionGameListPath,
                                              switchNames, 2, 0);
  settings->collectionCoverEcho = 0;
  settings->collectionPs1Frame = 0;
  lunaAnimationDefaults(&settings->animations);
  settings->ps1CaseStyle = legacyChoice(device, ps1CaseStyleTempPath, ps1CaseStylePath,
                                        caseNames, 2, PS1_CASE_TALL);
  settings->orbsTheme = legacyChoice(device, orbsThemeTempPath, orbsThemePath,
                                     orbStyleNames, 2, ORBS_THEME_LUNA);
  settings->orbsAppearance = legacyChoice(device, orbsAppearanceTempPath, orbsAppearancePath,
                                          orbStyleNames, 2, ORBS_APPEARANCE_LUNA);
  settings->orbsColor = legacyChoice(device, orbsColorTempPath, orbsColorPath,
                                     orbsColorNames, ORBS_COLOR_COUNT, ORBS_COLOR_ORIGINAL);
  settings->orbShapes = legacyEnabledOrbShapes(target);
  settings->tailsColor = legacyChoice(device, tailsColorTempPath, tailsColorPath,
                                      orbsColorNames, ORBS_COLOR_COUNT, ORBS_COLOR_ORIGINAL);
}
