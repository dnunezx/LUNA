// LUNA appearance preferences: one validated record per metadata location.
#include "ui/appearance.h"
#include "ui/neo.h"
#include "ui/ring_menu.h"
#include "ui/view_state.h"
#include "devices/devices.h"
#include "options.h"
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define APPEARANCE_VERSION 15U
#define RECORD_LIMIT 4096
#define RECORD_WRITE_SIZE 2048
static const char *const recordNames[] = {
  "/appearance.cfg", "/appearance.cfg.tmp", "/appearance.cfg.bak"
};
// Stable preset names in appearance.cfg, independent of menu order.
const char *const lunaThemeNames[LUNA_THEME_COUNT] = {
  [LUNA_THEME_UNSET]="unset",
  [LUNA_THEME_LUNA]="LUNA",
  [LUNA_THEME_UNDERGROUND]="Underground",
  [LUNA_THEME_STATIC_X]="Static-X",
  [LUNA_THEME_PHANTOM]="Phantom",
  [LUNA_THEME_ECLIPSE]="Eclipse",
  [LUNA_THEME_INFERNO]="Inferno",
  [LUNA_THEME_GLACIER]="Glacier",
  [LUNA_THEME_MATRIX]="Matrix",
  [LUNA_THEME_SAKURA]="Sakura",
  [LUNA_THEME_THUNDER]="Thunder",
  [LUNA_THEME_NEBULA]="Nebula",
  [LUNA_THEME_SOLAR]="Solar",
  [LUNA_THEME_BLOOD_MOON]="Blood Moon",
  [LUNA_THEME_MIDNIGHT]="Midnight",
};
static const char *const cubeColors[LUNA_CUBE_COLOR_COUNT] = {
  "original", "cyan", "blue", "violet", "rose", "green", "gold"
};
static const char *const cubeFinishes[LUNA_CUBE_FINISH_COUNT] = {"clear", "frosted"};
static const char *const cubeGlows[LUNA_CUBE_GLOW_COUNT] = {"original", "soft", "off"};
static const char *const cubeMotions[] = {
  "original", "nexus", "lunar-orbit", "wave", "magnetic"
};
_Static_assert(sizeof(cubeMotions)/sizeof(*cubeMotions)==LUNA_CUBE_MOTION_COUNT,"Update cube motions");
static const char *const backgrounds[] = {
  "stars", "orbs", "red-clouds", "system-config", "neo",
  "aurora", "ronin", "torch", "tempest", "space-flight", "underground", "static-x", "phantom"
};
static const char *const glasses[] = {"original", "white-gray", "black", "cyber", "underground", "static-x", "phantom"};
static const char *const fonts[] = {"dejavu", "psbbn"};
static const char *const menuAccents[] = {"classic", "violet", "amber", "green", "red", "original"};
_Static_assert(sizeof(menuAccents)/sizeof(*menuAccents)==LUNA_ACCENT_COUNT,"Update menu accent keys");

static LunaMenuAccent activeAccent = LUNA_ACCENT_CLASSIC;
void uiMenuAccentSet(LunaMenuAccent accent) {
  activeAccent = (unsigned)accent < LUNA_ACCENT_COUNT ? accent : LUNA_ACCENT_CLASSIC;
}
LunaMenuAccent uiMenuAccent(void) { return activeAccent; }
const float *uiMenuAccentRGB(int disabled) {
  // Nexus Menu Accents. Keep the enabled and disabled colors at their
  // source precision until the renderer converts them for the GS.
  static const float rgb[LUNA_ACCENT_COUNT][2][3] = {
    [LUNA_ACCENT_CLASSIC] = {{.215f,.708f,.999f}, {.030f,.180f,.360f}},
    [LUNA_ACCENT_VIOLET]  = {{.770f,.530f,1.00f}, {.270f,.140f,.430f}},
    [LUNA_ACCENT_AMBER]   = {{1.00f,.640f,.160f}, {.420f,.240f,.055f}},
    [LUNA_ACCENT_GREEN]   = {{.320f,1.00f,.550f}, {.070f,.380f,.170f}},
    [LUNA_ACCENT_RED]     = {{1.00f,.200f,.130f}, {.430f,.055f,.035f}},
    // LUNA's neutral choice leaves headroom for the additive focus glow.
    [LUNA_ACCENT_ORIGINAL]= {{.875f,.875f,.875f}, {.375f,.375f,.375f}}
  };
  return rgb[activeAccent][!!disabled];
}
static const char *const switches[] = {"off", "on"};
static const char *const layouts[] = {"separate", "overlap"};
static const char *const cases[] = {"tall", "square"};
static const char *const themes[] = {"luna", "ps2-original"};
static const char *const colors[] = {"original", "cyan", "violet", "rose", "green", "gold", "white"};
static const char *const ringColors[] = {"original","cyan","blue","violet","rose","green","white","crimson"};
static const char *const ringInteriorColors[] = {"original","cyan","blue","violet","rose","green","white","crimson","dark"};
static const char *const spaceSpeeds[] = {"0","1","2","3","4","5","6","7","8"};
static const char *const spaceDepths[] = {"0","1","2","3","4"};
static const char *const animationModes[] = {"cinematic","instant"};
static const char *const animationTimings[] = {"instant","25","50","75","100","150","200"};
static const char *const animationBackgrounds[] = {"off","slow","normal","25"};
static const char *const animationEffects[] = {"off","reduced","full","25"};
static const char *const neoSpeeds[] = {"slow","normal","fast"};
static const char *const neoDensities[] = {"sparse","normal","dense"};
static const char *const neoColors[] = {"green","cyan","blue","violet","red","amber","white"};
_Static_assert(sizeof(neoSpeeds)/sizeof(*neoSpeeds)==NEO_SPEED_COUNT,"Update Neo speed storage names");
_Static_assert(sizeof(neoDensities)/sizeof(*neoDensities)==NEO_DENSITY_COUNT,"Update Neo density storage names");
_Static_assert(sizeof(neoColors)/sizeof(*neoColors)==NEO_COLOR_COUNT,"Update Neo color storage names");
_Static_assert(sizeof(ringColors)/sizeof(*ringColors)==LUNA_RING_COLOR_COUNT,"Update ring color storage names");
_Static_assert(sizeof(ringInteriorColors)/sizeof(*ringInteriorColors)==LUNA_RING_INTERIOR_COLOR_COUNT,"Update ring interior color storage names");
static const char *const views[UI_VIEW_ID_LIMIT] = {
  [UI_VIEW_CLASSIC] = "classic", [UI_VIEW_PSBBN] = "collection",
  [UI_VIEW_ORBIT] = "orbit", [UI_VIEW_ORBS] = "scroll", [UI_VIEW_3D] = "3d",
  [UI_VIEW_COLLECTION_V2] = "collection-v2"
};
static const char *const shapes[] = {
  "diamond", "cube", "octahedron", "sphere", "luna", "skull", "atom", "iron-cross",
  "spiral-galaxy", "ripple"
};

_Static_assert(sizeof(backgrounds) / sizeof(*backgrounds) == LIBRARY_BACKGROUND_COUNT, "Update background storage names");
_Static_assert(sizeof(glasses) / sizeof(*glasses) == GLASS_COLOR_COUNT, "Update glass storage names");
_Static_assert(sizeof(fonts) / sizeof(*fonts) == UI_FONT_COUNT, "Update font storage names");
_Static_assert(sizeof(colors) / sizeof(*colors) == ORBS_COLOR_COUNT, "Update color storage names");
_Static_assert(sizeof(shapes) / sizeof(*shapes) == ORB_SHAPE_PLAYTIME, "Update shape storage names");

typedef struct {
  const char *key;
  size_t offset;
  const char *const *names;
  unsigned count;
  int mask;
} AppearanceField;
#define FIELD(member, names, mask) {#member, offsetof(LunaAppearance, member), names, sizeof(names)/sizeof(*names), mask}
#define ANIM_FIELD(key,member,names) {key,offsetof(LunaAppearance,member),names,sizeof(names)/sizeof(*names),0}
static const AppearanceField fields[] = {
  FIELD(background, backgrounds, 0), FIELD(glassColor, glasses, 0),
  FIELD(font, fonts, 0), FIELD(ambientSound, switches, 0),
  FIELD(enabledViews, views, 1), FIELD(classicOverlap, layouts, 0),
  FIELD(collectionGameList, switches, 0), FIELD(ps1CaseStyle, cases, 0),
  FIELD(orbsTheme, themes, 0), FIELD(orbsAppearance, themes, 0),
  FIELD(orbsColor, colors, 0), FIELD(tailsColor, colors, 0),
  FIELD(orbShapes, shapes, 1), FIELD(ringColor, ringColors, 0),
  FIELD(spaceSpeed, spaceSpeeds, 0), FIELD(spaceDepth, spaceDepths, 0),
  FIELD(ringEffectsColor, ringColors, 0), FIELD(ringOrbInteriorColor, ringInteriorColors, 0),
  FIELD(neoSpeed, neoSpeeds, 0), FIELD(neoDensity, neoDensities, 0), FIELD(neoColor, neoColors, 0),
  FIELD(collectionCoverEcho, switches, 0),
  ANIM_FIELD("animation_mode",animations.mode,animationModes),
  ANIM_FIELD("cinematic_start_entry",animations.profiles[0].timing[0],animationTimings),
  ANIM_FIELD("cinematic_start_exit",animations.profiles[0].timing[1],animationTimings),
  ANIM_FIELD("cinematic_start_move",animations.profiles[0].timing[2],animationTimings),
  ANIM_FIELD("cinematic_menu_entry",animations.profiles[0].timing[3],animationTimings),
  ANIM_FIELD("cinematic_menu_exit",animations.profiles[0].timing[4],animationTimings),
  ANIM_FIELD("cinematic_menu_move",animations.profiles[0].timing[5],animationTimings),
  ANIM_FIELD("cinematic_library_move",animations.profiles[0].timing[6],animationTimings),
  ANIM_FIELD("cinematic_view_change",animations.profiles[0].timing[7],animationTimings),
  ANIM_FIELD("cinematic_artwork",animations.profiles[0].timing[8],animationTimings),
  ANIM_FIELD("cinematic_dialogs",animations.profiles[0].timing[9],animationTimings),
  ANIM_FIELD("cinematic_startup",animations.profiles[0].timing[10],animationTimings),
  ANIM_FIELD("cinematic_background",animations.profiles[0].background,animationBackgrounds),
  ANIM_FIELD("cinematic_effects",animations.profiles[0].effects,animationEffects),
  ANIM_FIELD("cinematic_blink",animations.profiles[0].blink,switches),
  ANIM_FIELD("instant_start_entry",animations.profiles[1].timing[0],animationTimings),
  ANIM_FIELD("instant_start_exit",animations.profiles[1].timing[1],animationTimings),
  ANIM_FIELD("instant_start_move",animations.profiles[1].timing[2],animationTimings),
  ANIM_FIELD("instant_menu_entry",animations.profiles[1].timing[3],animationTimings),
  ANIM_FIELD("instant_menu_exit",animations.profiles[1].timing[4],animationTimings),
  ANIM_FIELD("instant_menu_move",animations.profiles[1].timing[5],animationTimings),
  ANIM_FIELD("instant_library_move",animations.profiles[1].timing[6],animationTimings),
  ANIM_FIELD("instant_view_change",animations.profiles[1].timing[7],animationTimings),
  ANIM_FIELD("instant_artwork",animations.profiles[1].timing[8],animationTimings),
  ANIM_FIELD("instant_dialogs",animations.profiles[1].timing[9],animationTimings),
  ANIM_FIELD("instant_startup",animations.profiles[1].timing[10],animationTimings),
  ANIM_FIELD("instant_background",animations.profiles[1].background,animationBackgrounds),
  ANIM_FIELD("instant_effects",animations.profiles[1].effects,animationEffects),
  ANIM_FIELD("instant_blink",animations.profiles[1].blink,switches),
  FIELD(menuCubes.color, cubeColors, 0),
  FIELD(menuCubes.finish, cubeFinishes, 0),
  FIELD(menuCubes.glow, cubeGlows, 0),
  FIELD(themeBase, lunaThemeNames, 0),
  FIELD(menuCubes.motion, cubeMotions, 0),
  FIELD(menuAccent, menuAccents, 0),
};
#define FIELD_COUNT (sizeof(fields)/sizeof(*fields))
_Static_assert(FIELD_COUNT<64,"Appearance field mask capacity");
typedef struct {
  LunaAppearance settings;
  uint32_t generation;
} AppearanceRecord;
static struct {
  char root[PATH_MAX];
  AppearanceRecord record;
  int valid, error;
} cache;

void resetAppearanceCache(void) { memset(&cache, 0, sizeof(cache)); }

static const char *appearanceRoot(Target *target) {
  if (!target || !target->device) return NULL;
  struct DeviceMapEntry *device = target->device->metadev ? target->device->metadev : target->device;
  return device->mountpoint;
}

static uint32_t checksum(const char *bytes, size_t length) {
  uint32_t crc = UINT32_MAX;
  for (size_t i = 0; i < length; i++) {
    crc ^= (unsigned char)bytes[i];
    for (int bit = 0; bit < 8; bit++)
      crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
  }
  return ~crc;
}

static uint32_t *fieldValue(LunaAppearance *settings, const AppearanceField *field) {
  return (uint32_t *)((char *)settings + field->offset);
}

static int parseUnsigned(const char *text, uint32_t *value) {
  if (!text[0] || strspn(text, "0123456789") != strlen(text)) return -EINVAL;
  char *end;
  errno = 0;
  unsigned long parsed = strtoul(text, &end, 10);
  if (errno || *end || parsed > UINT32_MAX) return -EINVAL;
  *value = (uint32_t)parsed;
  return 0;
}

static int parseField(const AppearanceField *field, char *value, uint32_t *out) {
  *out = 0;
  // Retired backgrounds fall back without discarding the other preferences.
  if (field->offset == offsetof(LunaAppearance, background) &&
      (!strcmp(value, "gridrunner") || !strcmp(value, "midnight-cubes"))) {
    *out = LIBRARY_BACKGROUND_STARS;
    return 0;
  }
  if (field->offset == offsetof(LunaAppearance, orbsAppearance) && !strcmp(value, "luna-soft")) {
    *out = ORBS_APPEARANCE_LUNA;
    return 0;
  }
  if (field->mask && !strcmp(value, "none"))
    return field->offset == offsetof(LunaAppearance, orbShapes) ? 0 : -EINVAL;
  do {
    char *next = strchr(value, ',');
    if (next) *next++ = '\0';
    unsigned i;
    for (i = 0; i < field->count; i++)
      if (field->names[i] && !strcmp(value, field->names[i])) break;
    if (i == field->count || (!field->mask && next)) return -EINVAL;
    if (!field->mask) { *out = i; return 0; }
    if (*out & (1U << i)) return -EINVAL;
    *out |= 1U << i;
    if (!next) return 0;
    value = next;
  } while (*value);
  return -EINVAL;
}

static int validSettings(const LunaAppearance *settings) {
  for (unsigned i = 0; i < FIELD_COUNT; i++) {
    const AppearanceField *f = &fields[i];
    uint32_t value = *(const uint32_t *)((const char *)settings + f->offset);
    if (!f->mask) {
      if (value >= f->count || !f->names[value]) return 0;
    } else {
      if (!value && f->offset != offsetof(LunaAppearance, orbShapes)) return 0;
      for (unsigned bit = 0; bit < 32; bit++)
        if ((value & (1U << bit)) && (bit >= f->count || !f->names[bit])) return 0;
    }
  }
  return 1;
}

static int appearanceRecordMissing(const char *path, int openError) {
  // UDPFS OPEN reports ENOENT even when GETSTAT reports EIO for a missing record.
  if (!strncmp(path, "udpfs0:", 7)) return openError == ENOENT;
  return configFileMissing(path);
}

static int readRecord(const char *path, AppearanceRecord *record) {
  FILE *file = fopen(path, "rb");
  if (!file) return appearanceRecordMissing(path, errno) ? -ENOENT : -EIO;
  char bytes[RECORD_LIMIT + 1];
  size_t length = fread(bytes, 1, RECORD_LIMIT, file);
  int bad = ferror(file), extra = fgetc(file);
  if (ferror(file)) bad = 1;
  if (fclose(file)) bad = 1;
  if (bad) return -EIO;
  if (extra != EOF || !length || memchr(bytes, 0, length)) return -EINVAL;
  bytes[length] = '\0';
  char *lineEnd = strchr(bytes, '\n');
  if (!lineEnd || strncmp(bytes, "format=", 7)) return -EINVAL;
  *lineEnd = '\0';
  uint32_t version;
  int result = parseUnsigned(bytes + 7, &version);
  *lineEnd = '\n';
  if (result) return result;
  // Protect future formats even when an older supported backup exists.
  if (version > APPEARANCE_VERSION) return -ENOTSUP;
  if (version < 1U) return -EINVAL;
  char *footer = strstr(bytes, "\nchecksum=");
  if (!footer || strlen(footer + 1) != 18 || footer[18] != '\n') return -EINVAL;
  char *hex = footer + 10;
  if (strspn(hex, "0123456789abcdefABCDEF") != 8) return -EINVAL;
  uint32_t expected = (uint32_t)strtoul(hex, NULL, 16);
  if (checksum(bytes, (size_t)(footer + 1 - bytes)) != expected) return -EINVAL;
  *footer = '\0';
  memset(record, 0, sizeof(*record));
  // Older records retain Space Flight's original speed and depth defaults.
  lunaAnimationDefaults(&record->settings.animations);
  record->settings.spaceSpeed=4;
  record->settings.spaceDepth=2;
  record->settings.neoSpeed=NEO_SPEED_NORMAL;
  record->settings.neoDensity=NEO_DENSITY_NORMAL;
  record->settings.neoColor=NEO_COLOR_GREEN;
  record->settings.menuAccent=LUNA_ACCENT_CLASSIC;
  char *line = lineEnd + 1;
  lineEnd = strchr(line, '\n');
  if (!lineEnd) return -EINVAL;
  *lineEnd = '\0';
  if (strncmp(line, "generation=", 11) || parseUnsigned(line + 11, &record->generation) ||
      !record->generation) return -EINVAL;
  line = lineEnd + 1;
  uint64_t seen = 0;
  while (*line) {
    lineEnd = strchr(line, '\n');
    if (lineEnd) *lineEnd = '\0';
    char *equals = strchr(line, '=');
    if (!equals) return -EINVAL;
    *equals++ = '\0';
    unsigned i;
    for (i = 0; i < FIELD_COUNT; i++) if (!strcmp(line, fields[i].key)) break;
    if (i == FIELD_COUNT || (seen & (UINT64_C(1) << i)) ||
        parseField(&fields[i], equals, fieldValue(&record->settings, &fields[i]))) return -EINVAL;
    seen |= UINT64_C(1) << i;
    if (!lineEnd) break;
    line = lineEnd + 1;
  }
  // Appended fields retain their defaults, including the cover echo being Off.
  unsigned count=FIELD_COUNT-(version<9U?29:0)-(version<8U?1:0)-(version<7U?3:0)-(version<6U?1:0)-(version<5U?1:0)-(version==1U?3:version==2U?2:0);
  if(version<12U) count-=3;
  if(version<13U) count--;
  if(version<14U) count--; // Earlier saves use Original motion.
  if(version<15U) count--; // Earlier saves use Classic Blue.
  uint64_t required=(UINT64_C(1) << count)-1U;
  if(version>=9U && version<11U) {
    // Older Instant profiles can retain Off values alongside an adjusted
    // control. Upgrade those old zeros without losing nonzero adjustments.
    LunaAnimations defaults;
    lunaAnimationDefaults(&defaults);
    LunaAnimationProfile *instant=&record->settings.animations.profiles[LUNA_ANIMATION_INSTANT];
    const LunaAnimationProfile *preset=&defaults.profiles[LUNA_ANIMATION_INSTANT];
    for(unsigned i=0;i<LUNA_ANIM_COUNT;i++)
      if(!instant->timing[i])instant->timing[i]=preset->timing[i];
    if(!instant->background)instant->background=preset->background;
    if(!instant->effects)instant->effects=preset->effects;
    if(!instant->blink)instant->blink=preset->blink;
  }
  return seen == required && validSettings(&record->settings) ? 0 : -EINVAL;
}

static int serializeRecord(const AppearanceRecord *record, char bytes[RECORD_LIMIT]) {
  int length = snprintf(bytes, RECORD_LIMIT, "format=%u\ngeneration=%u\n", APPEARANCE_VERSION,
                        (unsigned)record->generation);
  for (unsigned i = 0; i < FIELD_COUNT; i++) {
    const AppearanceField *f = &fields[i];
    uint32_t value = *(const uint32_t *)((const char *)&record->settings + f->offset);
    char valueText[256] = {0};
    if (!f->mask) snprintf(valueText, sizeof(valueText), "%s", f->names[value]);
    else {
      for (unsigned bit = 0; bit < f->count; bit++) if (value & (1U << bit)) {
        size_t used = strlen(valueText);
        int added = snprintf(valueText + used, sizeof(valueText) - used, "%s%s",
                             used ? "," : "", f->names[bit]);
        if (added < 0 || (size_t)added >= sizeof(valueText) - used) return -EOVERFLOW;
      }
      if (!value) strcpy(valueText, "none");
    }
    int added = snprintf(bytes + length, RECORD_LIMIT - length, "%s=%s\n", f->key, valueText);
    if (added < 0 || added >= RECORD_LIMIT - length) return -EOVERFLOW;
    length += added;
  }
  // Keep replacements the same size using version-1's existing numeric format.
  // Leading zeroes in the generation preserve compatibility with older readers.
  const int padding = RECORD_WRITE_SIZE - 18 - length;
  if (padding < 0) return -EOVERFLOW;
  char *generation = strchr(bytes, '\n') + 1 + strlen("generation=");
  size_t offset = (size_t)(generation - bytes);
  memmove(generation + padding, generation, (size_t)length - offset);
  memset(generation, '0', (size_t)padding);
  length += padding;
  uint32_t crc = checksum(bytes, (size_t)length);
  int added = snprintf(bytes + length, RECORD_LIMIT - length, "checksum=%08x\n", (unsigned)crc);
  return added < 0 || added >= RECORD_LIMIT - length ? -EOVERFLOW : length + added;
}

static int readLatest(Target *target, AppearanceRecord *record, unsigned *unreadable) {
  const char *root = appearanceRoot(target);
  memset(record, 0, sizeof(*record));
  unsigned blocked = 0;
  if (unreadable) *unreadable = 0;
  if (!root) { loadLegacyAppearance(target, &record->settings); return -EINVAL; }
  int error = 0, found = 0;
  for (unsigned i = 0; i < 3; i++) {
    char path[PATH_MAX];
    AppearanceRecord candidate;
    int result = buildConfigFilePath(path, sizeof(path), root, recordNames[i]);
    if (!result) result = readRecord(path, &candidate);
    if (result == -EIO) blocked |= 1U << i;
    if (!result && (!found || candidate.generation > record->generation)) {
      *record = candidate;
      found = 1;
    }
    if (result == -ENOTSUP || (result && result != -ENOENT && result != -EINVAL && !error))
      error = result;
  }
  if (!found) loadLegacyAppearance(target, &record->settings);
  if (unreadable) *unreadable = blocked;
  // A verified record remains usable when an auxiliary copy is unreadable.
  // Keep those copies untouched when saving; never bypass a future format or
  // an unreadable primary, which may contain settings newer than our fallback.
  if (found && !(blocked & 1U) && error == -EIO) return 0;
  return error;
}

int loadAppearance(Target *target, LunaAppearance *settings) {
  if (!settings) return -EINVAL;
  const char *root = appearanceRoot(target);
  if (!root) { loadLegacyAppearance(target, settings); return -EINVAL; }
  if (!cache.valid || strcmp(cache.root, root)) {
    cache.valid = 0;
    if (strlen(root) >= sizeof(cache.root)) {
      loadLegacyAppearance(target, settings);
      return -ENAMETOOLONG;
    }
    cache.error = readLatest(target, &cache.record, NULL);
    strcpy(cache.root, root);
    // A transient read failure must not disable settings until a storage rescan.
    cache.valid = cache.error == 0;
  }
  *settings = cache.record.settings;
  return cache.error;
}

static int writeRecord(const char *path, const AppearanceRecord *record,
                       struct DeviceMapEntry *device) {
  char bytes[RECORD_LIMIT];
  int length = serializeRecord(record, bytes);
  if (length < 0) return length;
  // Reuse file entries: repeated unlink/create can leave newly written BDM
  // files unavailable. Fixed lengths also prevent stale bytes from old tails.
  // An oversized legacy copy can be recreated with recovery elsewhere intact.
  struct stat info;
  if (!stat(path, &info) && info.st_size > length && remove(path)) return -EIO;
  FILE *file = fopen(path, "r+b");
  if (!file && appearanceRecordMissing(path, errno)) file = fopen(path, "wb");
  if (!file) return -EIO;
  int result = fwrite(bytes, 1, (size_t)length, file) == (size_t)length ? 0 : -EIO;
  if (fclose(file)) result = -EIO;
  if (device->sync) device->sync();
  if (result) return result;
  AppearanceRecord verified;
  result = readRecord(path, &verified);
  if (result || verified.generation != record->generation ||
      memcmp(&verified.settings, &record->settings, sizeof(record->settings))) return -EIO;
  return 0;
}

int saveAppearance(Target *target, const LunaAppearance *settings) {
  const char *root = appearanceRoot(target);
  if (!root || !settings || !validSettings(settings)) return -EINVAL;
  char paths[3][PATH_MAX], directory[PATH_MAX];
  for (unsigned i = 0; i < 3; i++)
    if (buildConfigFilePath(paths[i], sizeof(paths[i]), root, recordNames[i])) return -ENAMETOOLONG;
  if (buildConfigFilePath(directory, sizeof(directory), root, NULL)) return -ENAMETOOLONG;
  AppearanceRecord previous;
  unsigned unreadable;
  int result = readLatest(target, &previous, &unreadable);
  if (result) return result;
  int unchanged = previous.generation && !memcmp(settings, &previous.settings, sizeof(*settings));
  if (!unchanged && previous.generation == UINT32_MAX) return -EOVERFLOW;
  const unsigned recoverySlots = (1U << 1) | (1U << 2);
  if (!unchanged && (unreadable & recoverySlots) == recoverySlots) return -EIO;
  struct stat info;
  if (stat(directory, &info) && mkdir(directory, 0777)) return -EIO;
  struct DeviceMapEntry *device = target->device->metadev ? target->device->metadev : target->device;
  // Establish a verified primary before reusing either recovery file. In
  // particular, the only surviving record may currently be the backup or tmp.
  AppearanceRecord primary;
  if (previous.generation && (readRecord(paths[0], &primary) ||
      primary.generation != previous.generation ||
      memcmp(&primary.settings, &previous.settings, sizeof(primary.settings)))) {
    result = writeRecord(paths[0], &previous, device);
    if (result) return result;
  }
  if (unchanged) {
    resetAppearanceCache();
    return 0;
  }
  // First migration also gets a recoverable snapshot of the imported settings.
  AppearanceRecord backup = previous;
  if (!backup.generation) backup.generation = 1;
  if (!unreadable) {
    result = writeRecord(paths[2], &backup, device);
    if (result) return result;
  }
  AppearanceRecord next = {.settings = *settings, .generation = backup.generation + 1};
  // With a verified primary, either readable recovery slot can stage the next
  // record. Preserve an unreadable slot rather than replacing unknown data.
  unsigned staged = unreadable & (1U << 1) ? 2 : 1;
  result = writeRecord(paths[staged], &next, device);
  if (result) return result;
  // Copy rather than rename: some PS2 filesystems cannot replace by rename.
  // The validated recovery copy survives until the primary is read back.
  result = writeRecord(paths[0], &next, device);
  if (result) return result;
  if (device->sync) device->sync();
  resetAppearanceCache();
  return 0;
}

#define GETTER(type, name, field) \
  type name(Target *target) { LunaAppearance settings; loadAppearance(target, &settings); return (type)settings.field; }
GETTER(LibraryBackground, loadLibraryBackground, background)
GETTER(GlassColorPreset, loadGlassColorPreset, glassColor)
GETTER(UIFont, loadUIFont, font)
GETTER(int, loadAmbientSoundEnabled, ambientSound)
GETTER(uint32_t, loadEnabledLibraryViews, enabledViews)
GETTER(int, loadClassicArtOverlap, classicOverlap)
GETTER(int, loadCollectionGameList, collectionGameList)
GETTER(Ps1CaseStyle, loadPs1CaseStyle, ps1CaseStyle)
GETTER(AmbientOrbsTheme, loadAmbientOrbsTheme, orbsTheme)
GETTER(AmbientOrbsAppearance, loadAmbientOrbsAppearance, orbsAppearance)
GETTER(uint32_t, loadEnabledOrbShapes, orbShapes)
AmbientOrbsColor loadAmbientOrbsColor(Target *target, AmbientOrbsColorPart part) {
  if (part != ORBS_COLOR_PART_ORBS && part != ORBS_COLOR_PART_TAILS) return ORBS_COLOR_ORIGINAL;
  LunaAppearance settings;
  loadAppearance(target, &settings);
  return (AmbientOrbsColor)(part == ORBS_COLOR_PART_ORBS ? settings.orbsColor : settings.tailsColor);
}
