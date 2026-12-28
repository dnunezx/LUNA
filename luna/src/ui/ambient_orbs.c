#include "ui/animation.h"
// Ambient Orbs: reusable animated formation asset.
#include "ui/view_internal.h"
#include "ui/ambient_orbs.h"
#include "ui/ps2_menu_scene.h"
#include "options.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// LUNA formations use twelve lights; the original PS2 behavior uses seven.
#define ORB_ORBIT_COUNT 7
#define ORB_COUNT 12
#define ORB_SPREAD_PERIOD_MS 4300
#define ORB_CONTRACT_PERIOD_MS 24000
#define ORB_PULSE_PERIOD_MS 1800
#define ORB_TRAIL_STEP_MS 40
#define ORB_TRAIL_SEGMENTS 6
#define ORB_PLAYTIME_TRAIL_STEP_MS 120
#define ORB_PLAYTIME_TRAIL_SEGMENTS 18
#define ORB_PLAYTIME_TRAIL_MS (ORB_PLAYTIME_TRAIL_STEP_MS * ORB_PLAYTIME_TRAIL_SEGMENTS)
#define ORB_BREAKUP_TRAIL_STEP_MS 60
#define ORB_TRAIL_SAMPLE_CAPACITY (ORB_PLAYTIME_TRAIL_MS / ORB_BREAKUP_TRAIL_STEP_MS + 2)
#define ORB_FORMATION_PERIOD_MS 4600
#define ORB_SPLASH_FORMATION_PERIOD_MS 1800
#define ORB_FORMATION_MORPH_MS 1000
#define ORB_SPLASH_FORMATION_MORPH_MS 550
#define ORB_PLAYTIME_MS 17000
#define ORB_PLAYTIME_ENTRY_MS 400
#define ORB_PLAYTIME_SWEEP_X_MS 12000
#define ORB_PLAYTIME_SWEEP_Y_MS 16000
#define ORB_DIAMOND_ROTATION_MS 7200
#define ORB_CUBE_ROTATION_MS 8000
#define ORB_OCTAHEDRON_ROTATION_MS 7600
#define ORB_SPHERE_ROTATION_MS 8200
#define ORB_GALAXY_ROTATION_MS 9400
#define ORB_RIPPLE_PERIOD_MS 2800
#define ORB_SPEED_SWELL_PERIOD_MS 12000
#define ORB_SELECTION_PULSE_MS 1100
#define ORB_SIZE_PULSE_MS 2400
#define ORB_SELECTION_EVENT_COUNT 12
#define ORB_TRAIL_PROFILE_WIDTH 64
#define ORB_TRAIL_PROFILE_HEIGHT 64
static uint32_t glassStartMs;
static uint32_t backgroundStartMs;
static uint32_t orbitStartMs;
static uint32_t splashStartMs;
static int ambientOrbsBackgroundStyle;
static AmbientOrbsTheme ambientOrbsTheme = ORBS_THEME_LUNA;
static AmbientOrbsAppearance ambientOrbsAppearance = ORBS_APPEARANCE_LUNA;
static AmbientOrbsColor ambientOrbsColor = ORBS_COLOR_ORIGINAL;
static AmbientOrbsColor ambientTailsColor = ORBS_COLOR_ORIGINAL;
static uint32_t enabledOrbShapes = ORBS_SHAPES_ALL_MASK;
static int orbBackgroundColorsActive;
static const uint8_t orbPalette[ORBS_COLOR_COUNT][3] = {
    {0, 0, 0}, {0x52, 0xE0, 0xFF}, {0xB0, 0x82, 0xFF},
    {0xFF, 0x7A, 0xC6}, {0x72, 0xEC, 0xA0},
    {0xFF, 0xC4, 0x66}, {0xFF, 0xFF, 0xFF}};
static u32 originalHaloPixels[64 * 64] __attribute__((aligned(64)));
static u32 originalCorePixels[64 * 64] __attribute__((aligned(64)));
static GSTEXTURE originalHaloTexture;
static GSTEXTURE originalCoreTexture;
static int originalMasksLoaded;
static u32 orbTrailProfilePixels[ORB_TRAIL_PROFILE_WIDTH * ORB_TRAIL_PROFILE_HEIGHT] __attribute__((aligned(64)));
static GSTEXTURE orbTrailProfile = {
    .Width = ORB_TRAIL_PROFILE_WIDTH, .Height = ORB_TRAIL_PROFILE_HEIGHT,
    .PSM = GS_PSM_CT32, .Mem = orbTrailProfilePixels,
    .Filter = GS_FILTER_LINEAR, .Delayed = GS_SETTING_ON,
};
static int orbTrailProfileReady;
static u32 orbTrailProfileColors[2];
void resetAmbientOrbsTextures(void) {
  originalMasksLoaded = 0;
  originalHaloTexture.Vram = originalCoreTexture.Vram = 0;
  originalHaloTexture.VramClut = originalCoreTexture.VramClut = 0;
  orbTrailProfile.Vram = 0;
}
static uint32_t originalClockAnchorMs;
static uint32_t originalClockStartMs;
static uint32_t originalScatterPhase;
static int systemConfigClockReady;
static uint32_t systemConfigFrame;
static float systemConfigRadius;
static int16_t systemConfigTilt, systemConfigSpin;

enum { ORIGINAL_TRAIL_SEGMENTS = 43, ORIGINAL_TRAIL_STEP_MS = 50 };
typedef struct {
  uint32_t elapsedMs;
  float radius;
  Ps2MenuOrbRotation rotation[ORIGINAL_TRAIL_SEGMENTS + 1];
} SystemConfigOrbScene;
static uint32_t orbSelectionEvents[ORB_SELECTION_EVENT_COUNT];
static uint32_t orbLastSelectionEventMs;
static int orbSelectionEventNext;
static int orbSelectionEventCount;
static int orbObservedSelection = -1;

typedef struct {
  float x;
  float y;
  int depth;
} GlassPoint;

typedef struct {
  float yawSine, yawCosine;
  float pitchSine, pitchCosine;
  float rollSine, rollCosine;
} GlassRotation;

static const int glassSin[32] = {0,   25,  49,  71,  90,  106, 117, 125, 127, 125, 117, 106, 90,  71,  49,  25,
                                 0,  -25, -49, -71, -90, -106, -117, -125, -127, -125, -117, -106, -90, -71, -49, -25};

static float orbWave(uint32_t phase);

static uint32_t glassPhase(uint32_t elapsedMs, uint32_t periodMs, uint32_t offsetMs) {
  return (uint32_t)((((uint64_t)(elapsedMs + offsetMs)) << 16) / periodMs);
}

static void projectCrystalPointRotated(GlassPoint *point, float centerX, float centerY,
                                       int size, const GlassRotation *rotation,
                                       int sourceX, int sourceY, int sourceZ) {
  const float yawX = sourceX * rotation->yawCosine - sourceZ * rotation->yawSine;
  const float yawZ = sourceX * rotation->yawSine + sourceZ * rotation->yawCosine;
  const float pitchY = sourceY * rotation->pitchCosine - yawZ * rotation->pitchSine;
  const float pitchZ = sourceY * rotation->pitchSine + yawZ * rotation->pitchCosine;
  const float rollX = yawX * rotation->rollCosine - pitchY * rotation->rollSine;
  const float rollY = yawX * rotation->rollSine + pitchY * rotation->rollCosine;
  const float perspective = 640.0f - pitchZ;

  point->x = centerX + rollX * size * 640.0f / (127.0f * perspective);
  point->y = centerY - rollY * size * 640.0f / (127.0f * perspective);
  point->depth = (int)pitchZ;
}

static void projectCrystalPoint(GlassPoint *point, float centerX, float centerY, int size,
                                uint32_t yawPhase, uint32_t pitchPhase, uint32_t rollPhase,
                                int sourceX, int sourceY, int sourceZ) {
  const GlassRotation rotation = {
      orbWave(yawPhase) / 127.0f, orbWave(yawPhase + (8 << 11)) / 127.0f,
      orbWave(pitchPhase) / 127.0f, orbWave(pitchPhase + (8 << 11)) / 127.0f,
      orbWave(rollPhase) / 127.0f, orbWave(rollPhase + (8 << 11)) / 127.0f};
  projectCrystalPointRotated(point, centerX, centerY, size, &rotation,
                             sourceX, sourceY, sourceZ);
}

void resetAmbientOrbs(uint32_t startMs) {
  glassStartMs = startMs;
  // Library rendering passes background-clock time to the orb draw functions.
  backgroundStartMs = lunaAnimationNow(LUNA_ANIM_CLOCK_BACKGROUND, startMs);
  systemConfigClockReady = 0;
  orbitStartMs = 0;
  splashStartMs = 0;
  orbObservedSelection = -1;
  orbSelectionEventNext = 0;
  orbSelectionEventCount = 0;
}

void setAmbientOrbsShapes(uint32_t enabledShapes, uint32_t now) {
  enabledShapes &= ORBS_SHAPES_ALL_MASK;
  if (enabledOrbShapes != enabledShapes) {
    enabledOrbShapes = enabledShapes;
    resetAmbientOrbs(now);
  }
}

void setAmbientOrbsTheme(AmbientOrbsTheme theme, uint32_t now) {
  if (theme != ORBS_THEME_PS2_ORIGINAL)
    theme = ORBS_THEME_LUNA;
  if (ambientOrbsTheme == theme)
    return;
  ambientOrbsTheme = theme;
  if (theme == ORBS_THEME_PS2_ORIGINAL) {
    // Sample the console clock once; the frame timer supplies its millisecond
    // fraction without asking the CDVD RPC service on every frame.
    const uint32_t stamp = getTimestamp();
    const uint32_t hour = (stamp >> 12) & 31U;
    const uint32_t minute = (stamp >> 6) & 63U;
    const uint32_t second = stamp & 63U;
    originalClockStartMs =
        ((hour < 24 ? hour : 0) * 3600U +
         (minute < 60 ? minute : 0) * 60U +
         (second < 60 ? second : 0)) * 1000U;
    originalClockAnchorMs = lunaAnimationNow(LUNA_ANIM_CLOCK_BACKGROUND, now);
    originalScatterPhase = stamp & 0xFFFFU;
  }
}

static uint32_t originalReadLE32(const unsigned char *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
         (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

// TEXIMAGE is a ROMDIR inside the console BIOS. Its file offsets are
// relative to the start of TEXIMAGE and rounded up to 16-byte boundaries.
static int originalFindResource(FILE *rom, const char *name,
                                long *offset, uint32_t *size) {
  unsigned char entry[16];
  long fileOffset = 0;
  if (fseek(rom, 0, SEEK_SET))
    return -1;
  for (int index = 0; index < 256; index++) {
    if (fread(entry, 1, sizeof(entry), rom) != sizeof(entry) || !entry[0])
      break;
    const uint32_t fileSize = originalReadLE32(entry + 12);
    if (!memcmp(entry, name, strlen(name)) && entry[strlen(name)] == 0) {
      *offset = fileOffset;
      *size = fileSize;
      return 0;
    }
    fileOffset += (fileSize + 15U) & ~15U;
  }
  return -1;
}

static int originalExpandMask(FILE *rom, long offset, uint32_t size,
                              u32 *pixels) {
  // The retail TEXCNAVI and TEXCBLUR entries are smaller than 2 KiB.
  unsigned char source[4096];
  unsigned char mask[64 * 64];
  if (size < 8 || size > sizeof(source) ||
      fseek(rom, offset, SEEK_SET) ||
      fread(source, 1, size, rom) != size ||
      originalReadLE32(source) != sizeof(mask))
    return -1;
  uint32_t descriptor = 0;
  uint32_t position = 4;
  int flagsLeft = 0;
  int shift = 0, backMask = 0;
  for (int output = 0; output < sizeof(mask);) {
    if (!flagsLeft) {
      if (position + 4 > size)
        return -1;
      descriptor = ((uint32_t)source[position] << 24) |
                   ((uint32_t)source[position + 1] << 16) |
                   ((uint32_t)source[position + 2] << 8) |
                   source[position + 3];
      position += 4;
      int mode = descriptor & 3;
      shift = 14 - mode;
      backMask = 0x3fff >> mode;
      flagsLeft = 30;
    }
    if (position >= size)
      return -1;
    int value = source[position++];
    if (descriptor & 0x80000000U) {
      if (position >= size)
        return -1;
      int code = (value << 8) | source[position++];
      int back = 1 + (code & backMask);
      int count = 3 + (code >> shift);
      if (back > output || count > (int)sizeof(mask) - output)
        return -1;
      while (count--) {
        mask[output] = mask[output - back];
        output++;
      }
    } else {
      mask[output++] = value;
    }
    descriptor <<= 1;
    flagsLeft--;
  }
  for (int i = 0; i < sizeof(mask); i++)
    pixels[i] = 0xffffffU | (uint32_t)mask[i] << 24;
  return 0;
}

static void originalInitTexture(GSTEXTURE *texture, u32 *pixels) {
  memset(texture, 0, sizeof(*texture));
  texture->Width = 64;
  texture->Height = 64;
  texture->PSM = GS_PSM_CT32;
  texture->Mem = pixels;
  texture->Filter = GS_FILTER_LINEAR;
  texture->Delayed = GS_SETTING_ON;
}

static int originalLoadMasks(void) {
  if (originalMasksLoaded)
    return 0;
  FILE *rom = fopen("rom0:TEXIMAGE", "rb");
  if (rom == NULL)
    return -1;
  long haloOffset, coreOffset;
  uint32_t haloSize, coreSize;
  int result = originalFindResource(rom, "TEXCBLUR", &haloOffset, &haloSize) ||
               originalFindResource(rom, "TEXCNAVI", &coreOffset, &coreSize) ||
               originalExpandMask(rom, haloOffset, haloSize, originalHaloPixels) ||
               originalExpandMask(rom, coreOffset, coreSize, originalCorePixels);
  fclose(rom);
  if (result)
    return -1;
  originalInitTexture(&originalHaloTexture, originalHaloPixels);
  originalInitTexture(&originalCoreTexture, originalCorePixels);
  originalMasksLoaded = 1;
  return 0;
}

int loadAmbientOrbsSystemConfigAssets(void) {
  return originalLoadMasks();
}

int setAmbientOrbsAppearance(AmbientOrbsAppearance appearance) {
  if (appearance == ORBS_APPEARANCE_PS2_ORIGINAL && originalLoadMasks())
    return -1;
  ambientOrbsAppearance = appearance == ORBS_APPEARANCE_PS2_ORIGINAL ?
                          appearance : ORBS_APPEARANCE_LUNA;
  return 0;
}

void setAmbientOrbsColor(AmbientOrbsColorPart part, AmbientOrbsColor color) {
  if (color < ORBS_COLOR_ORIGINAL || color >= ORBS_COLOR_COUNT)
    color = ORBS_COLOR_ORIGINAL;
  if (part == ORBS_COLOR_PART_ORBS)
    ambientOrbsColor = color;
  else if (part == ORBS_COLOR_PART_TAILS)
    ambientTailsColor = color;
}

static void orbTintColor(int *red, int *green, int *blue,
                         AmbientOrbsColorPart part) {
  const AmbientOrbsColor color = part == ORBS_COLOR_PART_ORBS ?
                                  ambientOrbsColor : ambientTailsColor;
  if (!orbBackgroundColorsActive ||
      ambientOrbsAppearance == ORBS_APPEARANCE_PS2_ORIGINAL ||
      color == ORBS_COLOR_ORIGINAL)
    return;
  int brightness = *red;
  if (*green > brightness)
    brightness = *green;
  if (*blue > brightness)
    brightness = *blue;
  *red = orbPalette[color][0] * brightness / 255;
  *green = orbPalette[color][1] * brightness / 255;
  *blue = orbPalette[color][2] * brightness / 255;
}

static uint64_t orbLightColor(int red, int green, int blue, int alpha,
                              AmbientOrbsColorPart part) {
  const AmbientOrbsColor color = part == ORBS_COLOR_PART_ORBS ?
                                  ambientOrbsColor : ambientTailsColor;
  if (ambientOrbsAppearance == ORBS_APPEARANCE_PS2_ORIGINAL)
    return GS_SETREG_RGBA(red, green, blue, alpha);
  if (!orbBackgroundColorsActive || color == ORBS_COLOR_ORIGINAL)
    return glassLightColor(red, green, blue, alpha);
  orbTintColor(&red, &green, &blue, part);
  return GS_SETREG_RGBA(red, green, blue, alpha);
}

static uint32_t orbBackgroundElapsed(uint32_t now) {
  return lunaAnimationNow(LUNA_ANIM_CLOCK_BACKGROUND, now) - backgroundStartMs;
}

void resetAmbientOrbsOrbit(uint32_t now) {
  orbitStartMs = orbBackgroundElapsed(now);
}

void resetAmbientOrbsSplash(uint32_t now) {
  splashStartMs = now - glassStartMs;
}

static uint32_t glassElapsedMs(uint32_t now) {
  return now - glassStartMs;
}

// Cubic interpolation keeps the orb path and its velocity smooth between the
// 32 entries in the shared sine table. gsKit accepts fractional coordinates.
static float orbWave(uint32_t phase) {
  const int index = (phase >> 11) & 31;
  const float p0 = glassSin[(index + 31) & 31];
  const float p1 = glassSin[index];
  const float p2 = glassSin[(index + 1) & 31];
  const float p3 = glassSin[(index + 2) & 31];
  const float t = (phase & 2047) / 2048.0f;
  return 0.5f * ((2.0f * p1) +
                 t * ((p2 - p0) +
                      t * ((2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) +
                           t * (-p0 + 3.0f * p1 - 3.0f * p2 + p3))));
}

static void orbSelectionChanged(int selectedTitleIdx, uint32_t elapsedMs) {
  if (orbObservedSelection < 0) {
    orbObservedSelection = selectedTitleIdx;
    return;
  }
  if (selectedTitleIdx == orbObservedSelection)
    return;
  orbObservedSelection = selectedTitleIdx;
  // Held navigation can advance quickly; keep a short burst readable.
  if (orbSelectionEventCount > 0 &&
      elapsedMs - orbLastSelectionEventMs < 120)
    return;
  orbSelectionEvents[orbSelectionEventNext] = elapsedMs;
  orbSelectionEventNext = (orbSelectionEventNext + 1) % ORB_SELECTION_EVENT_COUNT;
  if (orbSelectionEventCount < ORB_SELECTION_EVENT_COUNT)
    orbSelectionEventCount++;
  orbLastSelectionEventMs = elapsedMs;
}

void observeAmbientOrbsSelection(int selectedTitleIdx, uint32_t now) {
  orbSelectionChanged(selectedTitleIdx, orbBackgroundElapsed(now));
}

static float orbSelectionPulse(uint32_t elapsedMs) {
  if(!lunaAnimationBlink())return 0;
  float strongest = 0.0f;
  for (int i = 0; i < orbSelectionEventCount; i++) {
    if (elapsedMs < orbSelectionEvents[i])
      continue;
    const uint32_t age = elapsedMs - orbSelectionEvents[i];
    if (age >= ORB_SELECTION_PULSE_MS)
      continue;
    const float pulse = orbWave((age * 32768U) /
                                ORB_SELECTION_PULSE_MS) / 127.0f;
    if (pulse > strongest)
      strongest = pulse;
  }
  return strongest;
}

static uint32_t orbAnimationMs(uint32_t elapsedMs, uint32_t movementMs) {
  // A slow phase swell changes speed smoothly without jumping between paths.
  float animated = (float)movementMs +
                   orbWave(glassPhase(movementMs, ORB_SPEED_SWELL_PERIOD_MS, 0)) *
                       420.0f / 127.0f;
  float selectionAdvance = 0.0f;
  for (int i = 0; i < orbSelectionEventCount; i++) {
    if (elapsedMs < orbSelectionEvents[i])
      continue;
    const uint32_t age = elapsedMs - orbSelectionEvents[i];
    if (age < ORB_SELECTION_PULSE_MS)
      selectionAdvance += orbWave((age * 32768U) /
                                   ORB_SELECTION_PULSE_MS) * 110.0f / 127.0f;
  }
  if (selectionAdvance > 160.0f)
    selectionAdvance = 160.0f;
  animated += selectionAdvance;
  return animated > 0.0f ? (uint32_t)animated : 0;
}

static void drawOrbGlowDisc(float centerX, float centerY, float radius,
                            int z, uint64_t centerColor, uint64_t edgeColor) {
  const float scale = radius / 127.0f;
  for (int i = 0; i < 16; i++) {
    const int point = i * 2;
    const int next = (point + 2) & 31;
    const float x1 = centerX + glassSin[(point + 8) & 31] * scale;
    const float y1 = centerY + glassSin[point] * scale;
    const float x2 = centerX + glassSin[(next + 8) & 31] * scale;
    const float y2 = centerY + glassSin[next] * scale;
    gsKit_prim_triangle_gouraud(gsGlobal, centerX, centerY, x1, y1, x2, y2,
                                z, centerColor, edgeColor, edgeColor);
  }
}

typedef struct {
  float breath;
  float scale;
} OrbMotion;

static OrbMotion orbMotion(uint32_t elapsedMs) {
  OrbMotion motion;
  if(!lunaAnimationBlink())return (OrbMotion){0,100};
  motion.breath = orbWave(glassPhase(elapsedMs, ORB_SPREAD_PERIOD_MS, 0));
  // Fast grouping rides on a slower swell, as in the reference animation.
  const float slowScale = 80.0f + orbWave(glassPhase(elapsedMs,
                                  ORB_CONTRACT_PERIOD_MS, 0) + (8 << 11)) * 20.0f / 127.0f;
  const float pulseScale = 92.0f + orbWave(glassPhase(elapsedMs,
                                   ORB_PULSE_PERIOD_MS, 0) + (8 << 11)) * 8.0f / 127.0f;
  motion.scale = slowScale * pulseScale / 100.0f;
  return motion;
}

typedef struct {
  int x1, y1, x2, y2;
} OrbLogoStroke;

// Solid alpha bounds from res/gfx/luna-logo-white.png (710x109). These twelve
// rectangles match its visible pixels except for one antialiased edge pixel.
static const OrbLogoStroke orbLogoStrokes[ORB_COUNT] = {
  {0, 0, 11, 106}, {0, 95, 139, 106},
  {191, 0, 202, 106}, {318, 0, 329, 59}, {191, 95, 329, 106},
  {381, 0, 520, 11}, {381, 47, 393, 106}, {509, 0, 520, 106},
  {572, 0, 710, 11}, {572, 47, 583, 106}, {699, 0, 710, 106},
  {572, 47, 710, 59}
};

typedef struct {
  uint32_t cycle;
  uint32_t phaseStartMs;
  uint32_t morphMs;
  uint32_t previousPhaseStartMs;
  uint32_t previousMorphMs;
  uint32_t random;
  uint32_t startMs;
  uint32_t epochMs;
  uint32_t shapeMask;
  OrbShape from;
  OrbShape to;
  OrbShape previousFrom;
  OrbShape previousTo;
  OrbShape lastShape;
  int initialized;
} OrbFormation;

typedef struct {
  float x, y, opacity;
} OrbTrailPosition;

typedef struct {
  uint32_t formationMs, animationMs;
  OrbTrailPosition positions[ORB_COUNT];
} OrbTrailSample;

static struct {
  OrbFormation formation;
  int viewport[6];
  OrbTrailSample samples[ORB_TRAIL_SAMPLE_CAPACITY];
} orbTrailCache;

static OrbShape pickEnabledOrbShape(uint32_t mask, OrbShape previous,
                                     uint32_t choice) {
  mask &= ORBS_SHAPES_ALL_MASK;
  const uint32_t previousBit = previous < ORB_SHAPE_PLAYTIME ? 1U << previous : 0;
  if (mask & ~previousBit)
    mask &= ~previousBit;
  OrbShape candidates[ORB_SHAPE_PLAYTIME];
  int count = 0;
  for (int shape = 0; shape < ORB_SHAPE_PLAYTIME; shape++)
    if (mask & (1U << shape))
      candidates[count++] = (OrbShape)shape;
  return count ? candidates[choice % count] : ORB_SHAPE_PLAYTIME;
}

static OrbShape nextEnabledOrbitShape(OrbShape previous) {
  static const OrbShape order[] = {
    ORB_SHAPE_CUBE, ORB_SHAPE_OCTAHEDRON, ORB_SHAPE_LUNA,
    ORB_SHAPE_SKULL, ORB_SHAPE_ATOM, ORB_SHAPE_DIAMOND, ORB_SHAPE_SPHERE,
    ORB_SHAPE_IRON_CROSS, ORB_SHAPE_SPIRAL_GALAXY, ORB_SHAPE_RIPPLE
  };
  _Static_assert(sizeof(order) / sizeof(*order) == ORB_SHAPE_PLAYTIME, "Update Orbit shape order");
  int start = -1;
  for (int i = 0; i < ORB_SHAPE_PLAYTIME; i++)
    if (order[i] == previous)
      start = i;
  for (int offset = 1; offset <= ORB_SHAPE_PLAYTIME; offset++) {
    const OrbShape shape = order[(start + offset) % ORB_SHAPE_PLAYTIME];
    if (enabledOrbShapes & (1U << shape))
      return shape;
  }
  return ORB_SHAPE_PLAYTIME;
}

static OrbFormation *orbFormationAt(uint32_t elapsedMs, int formationMode) {
  static OrbFormation sharedFormation;
  static OrbFormation orbitFormation;
  static OrbFormation splashFormation;
  OrbFormation *formation = formationMode == 2 ? &splashFormation :
                            formationMode == 1 ? &orbitFormation : &sharedFormation;
  const uint32_t epochMs = formationMode == 2 ? splashStartMs :
                           formationMode == 1 ? orbitStartMs : 0;
  const uint32_t shapeMs = ORB_FORMATION_PERIOD_MS;
  const uint32_t pairMs = shapeMs + ORB_PLAYTIME_MS;
  const uint32_t relativeMs = elapsedMs >= epochMs ? elapsedMs - epochMs : 0;
  const uint32_t cycle = formationMode == 2 ?
                         relativeMs / ORB_SPLASH_FORMATION_PERIOD_MS :
                         (relativeMs / pairMs) * 2U +
                         (relativeMs % pairMs >= shapeMs ? 1U : 0U);
  const uint32_t shapeMask = formationMode == 2 ? 0 : enabledOrbShapes;
  if (!formation->initialized || formation->startMs != glassStartMs ||
      formation->epochMs != epochMs || formation->shapeMask != shapeMask ||
      cycle < formation->cycle) {
    formation->cycle = 0;
    formation->phaseStartMs = epochMs;
    formation->morphMs = 0;
    formation->previousPhaseStartMs = epochMs;
    formation->previousMorphMs = 0;
    formation->random = glassStartMs ^ 0xA341316CU ^
                        ((uint32_t)formationMode * 0x9E3779B9U);
    formation->startMs = glassStartMs;
    formation->epochMs = epochMs;
    formation->shapeMask = shapeMask;
    formation->from = formationMode == 2 ? ORB_SHAPE_LUNA :
                      formationMode == 1 ? nextEnabledOrbitShape(ORB_SHAPE_PLAYTIME) :
                      pickEnabledOrbShape(enabledOrbShapes, ORB_SHAPE_PLAYTIME, 0);
    formation->to = formation->from;
    formation->previousFrom = formation->from;
    formation->previousTo = formation->to;
    formation->lastShape = formation->to;
    formation->initialized = 1;
  }
  while (formation->cycle < cycle) {
    formation->previousFrom = formation->from;
    formation->previousTo = formation->to;
    formation->previousPhaseStartMs = formation->phaseStartMs;
    formation->previousMorphMs = formation->morphMs;
    formation->from = formation->to;
    formation->cycle++;
    if (formationMode == 2) {
      // Loading owns a fixed LUNA <-> Cube loop, separate from Playtime.
      formation->phaseStartMs = formation->epochMs +
          formation->cycle * ORB_SPLASH_FORMATION_PERIOD_MS;
      formation->to = formation->from == ORB_SHAPE_LUNA ?
                       ORB_SHAPE_CUBE : ORB_SHAPE_LUNA;
      formation->morphMs = ORB_SPLASH_FORMATION_MORPH_MS;
      continue;
    }
    formation->phaseStartMs = formation->epochMs +
        (formation->cycle / 2U) * pairMs +
        (formation->cycle & 1U ? shapeMs : 0U);
    if (formation->cycle & 1U) {
      formation->lastShape = formation->from;
      formation->to = ORB_SHAPE_PLAYTIME;
      formation->morphMs = ORB_PLAYTIME_ENTRY_MS;
    } else if (formationMode == 1) {
      formation->to = nextEnabledOrbitShape(formation->lastShape);
      formation->morphMs = ORB_FORMATION_MORPH_MS;
    } else {
      formation->random = formation->random * 1664525U + 1013904223U;
      formation->to = pickEnabledOrbShape(enabledOrbShapes, formation->lastShape,
                                           formation->random);
      formation->morphMs = ORB_FORMATION_MORPH_MS;
    }
  }
  return formation;
}

static float orbLogoScale(int radiusX, const OrbMotion *motion) {
  const float breath = 0.85f + motion->scale / 500.0f;
  return radiusX * 2.4f * breath / 710.0f;
}

static void orbPlaytimePosition(int index, uint32_t animationMs,
                                const OrbMotion *motion,
                                float *x, float *y, float *depth) {
  // Three staggered groups roam the screen on different horizontal and
  // vertical cycles. Each group's followers weave around their leader.
  const int group = index / 4;
  const int follower = index % 4;
  const uint32_t travelMs = animationMs + 1600U - follower * 420U;
  const uint32_t phaseX = glassPhase(travelMs, ORB_PLAYTIME_SWEEP_X_MS,
                                      (uint32_t)group * 4000U);
  const uint32_t phaseY = glassPhase(travelMs, ORB_PLAYTIME_SWEEP_Y_MS,
                                      (uint32_t)group * 5300U);
  const float weave = orbWave(phaseX * 2U +
                              (group & 1 ? 8192U : 0U)) / 127.0f;
  const float breath = 1.0f + motion->breath * 0.02f / 127.0f;
  const float width = gsGlobal->Width;
  const float height = gsGlobal->Height;
  *x = width * (0.5f + breath *
                (orbWave(phaseX + 16384U) / 127.0f * 0.41f +
                 weave * 0.012f));
  *y = height * (0.5f + breath *
                 (orbWave(phaseY) / 127.0f * 0.36f +
                  weave * (follower & 1 ? 0.018f : -0.018f)));
  *depth = 65.0f + orbWave(phaseX) * 24.0f / 127.0f;
}

static GlassPoint orbEllipsePoint(int centerX, int centerY, int radiusX, int radiusY,
                                  uint32_t angle, float radius, float tilt) {
  const float sine = orbWave(angle) / 127.0f;
  return (GlassPoint){
      .x = centerX + radiusX * radius * orbWave(angle + 16384U) / 127.0f,
      .y = centerY + radiusY * radius * tilt * sine,
      .depth = (int)(sine * radius * 100.0f),
  };
}

static GlassPoint orbGalaxyPoint(int arm, float along, uint32_t rotation, const OrbMotion *motion,
                                 int centerX, int centerY, int radiusX, int radiusY) {
  const uint32_t angle = rotation + (uint32_t)arm * 32768U + (uint32_t)(along * 60948.0f);
  const float radius = (0.12f + 0.98f * along) * (1.0f + motion->breath * 0.0004f);
  return orbEllipsePoint(centerX, centerY, radiusX, radiusY, angle, radius, 0.82f);
}

static GlassPoint orbRipplePoint(float along, uint32_t elapsedMs, uint32_t rotation,
                                 int centerX, int centerY, int radiusX, int radiusY) {
  const uint32_t angle = (uint32_t)(along * 65536.0f);
  // Stagger the wave around the ring, including across its seam.
  const uint32_t delay = (uint32_t)((127.0f + orbWave(angle)) * 2.8f);
  const uint32_t phase = glassPhase(elapsedMs, ORB_RIPPLE_PERIOD_MS, delay) & 65535U;
  const float swell = phase < 24576U ? phase / 24576.0f : (65536U - phase) / 40960.0f;
  const float radius = 0.18f + 0.87f * swell * swell * (3.0f - 2.0f * swell);
  return orbEllipsePoint(centerX, centerY, radiusX, radiusY, angle + rotation, radius, 0.72f);
}

// Share the projected curves between the lights and their formation outlines.
static void orbCurvedShapePoint(GlassPoint *point, OrbShape shape, int ring,
                                 uint32_t phase, uint32_t elapsedMs,
                                 const OrbMotion *motion, int centerX, int centerY,
                                 int radiusX, int radiusY) {
  float sourceX, sourceY, sourceZ;
  uint32_t yaw, pitch, roll;
  if (shape == ORB_SHAPE_SKULL) {
    phase &= 65535U;
    if (ring == 0 && phase <= 32768U) {
      // A round cranium joins the cheekbones and narrower squared jaw.
      sourceX = orbWave(phase + 16384U);
      sourceY = 25.0f + orbWave(phase) * 105.0f / 127.0f;
    } else if (ring == 0) {
      static const int jaw[10][2] = {
        {-127, 25}, {-105, -5}, {-75, -18}, {-65, -48}, {-65, -85},
        {65, -85}, {65, -48}, {75, -18}, {105, -5}, {127, 25}
      };
      const float along = (phase - 32768U) * 9.0f / 32768.0f;
      const int segment = (int)along;
      const float blend = along - segment;
      sourceX = jaw[segment][0] +
                (jaw[segment + 1][0] - jaw[segment][0]) * blend;
      sourceY = jaw[segment][1] +
                (jaw[segment + 1][1] - jaw[segment][1]) * blend;
    } else if (ring <= 2) {
      sourceX = (ring == 1 ? -48.0f : 48.0f) +
                orbWave(phase + 16384U) * 28.0f / 127.0f;
      sourceY = 35.0f + orbWave(phase) * 32.0f / 127.0f;
    } else if (ring == 3) {
      static const int nose[4][2] = {
        {-15, -15}, {0, 9}, {15, -15}, {-15, -15}
      };
      const float along = phase * 3.0f / 65536.0f;
      const int segment = (int)along;
      const float blend = along - segment;
      sourceX = nose[segment][0] +
                (nose[segment + 1][0] - nose[segment][0]) * blend;
      sourceY = nose[segment][1] +
                (nose[segment + 1][1] - nose[segment][1]) * blend;
    } else {
      // One continuous route lets a light draw the mouth and teeth.
      static const int teeth[10][2] = {
        {-65, -48}, {-30, -48}, {-30, -85}, {0, -85}, {0, -48},
        {30, -48}, {30, -85}, {65, -85}, {65, -48}, {-65, -48}
      };
      const float along = phase * 9.0f / 65536.0f;
      const int segment = (int)along;
      const float blend = along - segment;
      sourceX = teeth[segment][0] +
                (teeth[segment + 1][0] - teeth[segment][0]) * blend;
      sourceY = teeth[segment][1] +
                (teeth[segment + 1][1] - teeth[segment][1]) * blend;
    }
    sourceZ = ring == 0 ? 0.0f : 10.0f;
    yaw = (uint32_t)(int)(orbWave(glassPhase(elapsedMs, 11000, 0)) * 18.0f);
    pitch = (uint32_t)(int)(orbWave(glassPhase(elapsedMs, 9700, 0)) * 7.0f);
    roll = (uint32_t)(int)(orbWave(glassPhase(elapsedMs, 8600, 0)) * 9.0f);
  } else {
    // Three narrow ellipses tilted sixty degrees apart make an atom silhouette.
    const float alongX = orbWave(phase + 16384U);
    const float alongY = orbWave(phase) * 0.34f;
    const uint32_t tilt = (uint32_t)ring * 10923U;
    const float sine = orbWave(tilt) / 127.0f;
    const float cosine = orbWave(tilt + 16384U) / 127.0f;
    sourceX = alongX * cosine - alongY * sine;
    sourceY = alongX * sine + alongY * cosine;
    sourceZ = orbWave(phase) * 0.65f;
    yaw = (uint32_t)(int)(orbWave(glassPhase(elapsedMs, 12000, 0)) * 14.0f);
    pitch = (uint32_t)(int)(orbWave(glassPhase(elapsedMs, 10300, 0)) * 8.0f);
    roll = (uint32_t)(int)(orbWave(glassPhase(elapsedMs, 14000, 0)) * 7.0f);
  }
  const int smallerRadius = radiusX < radiusY ? radiusX : radiusY;
  projectCrystalPoint(point, centerX, centerY, smallerRadius * 83 / 100,
                      yaw, pitch, roll, (int)sourceX, (int)sourceY, (int)sourceZ);
  const float breath = 0.85f + motion->scale / 500.0f;
  point->x = centerX + (point->x - centerX) * breath;
  point->y = centerY + (point->y - centerY) * breath;
}

static void orbSkullLightPath(int index, uint32_t elapsedMs,
                              int *ring, uint32_t *phase) {
  if (index < 6) {
    *ring = 0;
    *phase = glassPhase(elapsedMs, 3300, 0) + (uint32_t)index * 65536U / 6U;
  } else if (index < 10) {
    *ring = 1 + (index - 6) / 2;
    *phase = glassPhase(elapsedMs, 1600U + (uint32_t)*ring * 180U, 0) +
             (uint32_t)(index & 1) * 32768U;
  } else {
    *ring = index == 10 ? 3 : 4;
    *phase = glassPhase(elapsedMs, index == 10 ? 1300U : 2400U, 0);
  }
}

static void orbIronCrossCorner(GlassPoint *point, int corner, uint32_t elapsedMs,
                                const OrbMotion *motion, int centerX, int centerY,
                                int radiusX, int radiusY) {
  // Eight broad arm corners and four inner corners trace one closed cross.
  static const int points[ORB_COUNT][2] = {
    {-64, -127}, {64, -127}, {28, -28},
    {127, -64}, {127, 64}, {28, 28},
    {64, 127}, {-64, 127}, {-28, 28},
    {-127, 64}, {-127, -64}, {-28, -28}
  };
  // Bounded sway keeps the flared arms facing the viewer throughout.
  const uint32_t yaw =
      (int)(orbWave(glassPhase(elapsedMs, 9200, 0)) * (2 << 11) / 127.0f);
  const uint32_t pitch =
      (int)(orbWave(glassPhase(elapsedMs, 11300, 1700)) * (1 << 11) / 127.0f);
  const uint32_t roll =
      (int)(orbWave(glassPhase(elapsedMs, 12700, 900)) * (1 << 10) / 127.0f);
  const int smallerRadius = radiusX < radiusY ? radiusX : radiusY;
  projectCrystalPoint(point, centerX, centerY,
                      smallerRadius * 86 / 100, yaw, pitch, roll,
                      points[corner][0], points[corner][1], 0);
  const float breath = 0.85f + motion->scale / 500.0f;
  point->x = centerX + (point->x - centerX) * breath;
  point->y = centerY + (point->y - centerY) * breath;
}

static void orbPatternPosition(OrbShape shape, int index, uint32_t elapsedMs,
                               const OrbMotion *motion, int centerX, int centerY,
                               int radiusX, int radiusY, float *x, float *y,
                               float *depth) {
  if (shape == ORB_SHAPE_PLAYTIME) {
    orbPlaytimePosition(index, elapsedMs, motion, x, y, depth);
    return;
  }
  if (shape == ORB_SHAPE_SPIRAL_GALAXY || shape == ORB_SHAPE_RIPPLE) {
    GlassPoint point;
    if (shape == ORB_SHAPE_SPIRAL_GALAXY) {
      const int lightsPerArm = ORB_COUNT / 2;
      const int arm = index / lightsPerArm;
      const int light = index % lightsPerArm;
      const uint32_t rotation = glassPhase(elapsedMs, ORB_GALAXY_ROTATION_MS, 0);
      const uint32_t drift = glassPhase(elapsedMs, 3900, light * 360U);
      const float along = (light + 0.5f + orbWave(drift) * (0.44f / 127.0f)) / lightsPerArm;
      point = orbGalaxyPoint(arm, along, rotation, motion, centerX, centerY, radiusX, radiusY);
    } else {
      point = orbRipplePoint(index / (float)ORB_COUNT, elapsedMs, glassPhase(elapsedMs, 14800, 0),
                             centerX, centerY, radiusX, radiusY);
    }
    *x = point.x;
    *y = point.y;
    *depth = 65.0f + point.depth / 5.0f;
    return;
  }
  if (shape == ORB_SHAPE_LUNA) {
    const OrbLogoStroke *stroke = &orbLogoStrokes[index];
    const float scale = orbLogoScale(radiusX, motion);
    const float left = centerX - 355.0f * scale;
    const float top = centerY - 54.5f * scale;
    const uint32_t phase = glassPhase(elapsedMs, 2200 +
                                      (uint32_t)(index % 4) * 230U,
                                      (uint32_t)index * 170U);
    const float along = (orbWave(phase) + 127.0f) / 254.0f;
    float logoX, logoY;
    if (stroke->x2 - stroke->x1 > stroke->y2 - stroke->y1) {
      logoX = stroke->x1 + (stroke->x2 - stroke->x1) * along;
      logoY = (stroke->y1 + stroke->y2) * 0.5f;
    } else {
      logoX = (stroke->x1 + stroke->x2) * 0.5f;
      logoY = stroke->y1 + (stroke->y2 - stroke->y1) * along;
    }
    *x = left + logoX * scale;
    *y = top + logoY * scale;
    *depth = 65.0f + orbWave(phase + 16384) * 20.0f / 127.0f;
    return;
  }
  if (shape == ORB_SHAPE_SKULL || shape == ORB_SHAPE_ATOM) {
    int ring = index / 4;
    uint32_t phase;
    if (shape == ORB_SHAPE_SKULL) {
      // Every light moves: six trace the outline, four the eyes, two the face.
      orbSkullLightPath(index, elapsedMs, &ring, &phase);
    } else {
      phase = glassPhase(elapsedMs, 2500U + (uint32_t)ring * 280U, 0);
      if (ring == 1)
        phase = 0U - phase;
      phase += (uint32_t)(index & 3) * 16384U + (uint32_t)ring * 8192U;
    }
    GlassPoint point;
    orbCurvedShapePoint(&point, shape, ring, phase, elapsedMs, motion,
                        centerX, centerY, radiusX, radiusY);
    *x = point.x;
    *y = point.y;
    *depth = 65.0f + point.depth / 5.0f;
    return;
  }
  if (shape == ORB_SHAPE_IRON_CROSS) {
    // Space the lights by distance along the perimeter, including its seam.
    // Each arm has a 128-unit cap and two sqrt(99^2 + 36^2) sloping sides.
    static const float edgeLengths[3] = {128.0f, 105.3423f, 105.3423f};
    const float perimeter = 4.0f * (edgeLengths[0] + 2.0f * edgeLengths[1]);
    const uint32_t phase = glassPhase(elapsedMs, 7200, 0) +
                           (uint32_t)index * 65536U / ORB_COUNT;
    float distance = (phase & 65535U) * perimeter / 65536.0f;
    int edge = 0;
    while (edge < ORB_COUNT - 1 && distance >= edgeLengths[edge % 3]) {
      distance -= edgeLengths[edge % 3];
      edge++;
    }
    const float along = distance / edgeLengths[edge % 3];
    GlassPoint a, b;
    orbIronCrossCorner(&a, edge, elapsedMs, motion, centerX, centerY,
                        radiusX, radiusY);
    orbIronCrossCorner(&b, (edge + 1) % ORB_COUNT, elapsedMs, motion,
                        centerX, centerY, radiusX, radiusY);
    *x = a.x + (b.x - a.x) * along;
    *y = a.y + (b.y - a.y) * along;
    *depth = 65.0f + (a.depth + (b.depth - a.depth) * along) / 5.0f;
    return;
  }
  if (shape == ORB_SHAPE_DIAMOND) {
    // A cut gem: four table corners, four wider girdle points, and a culet.
    // Three extra lights travel along facets to use the full orb set.
    static const int vertices[9][3] = {
      {-55, 80, -55}, {55, 80, -55},
      {55, 80, 55}, {-55, 80, 55},
      {0, 0, -127}, {127, 0, 0},
      {0, 0, 127}, {-127, 0, 0},
      {0, -127, 0}
    };
    static const int accentEdges[3][2] = {
      {0, 4}, {2, 6}, {5, 8}
    };
    int source[3];
    if (index < 9) {
      for (int axis = 0; axis < 3; axis++)
        source[axis] = vertices[index][axis];
    } else {
      const int accent = index - 9;
      const int a = accentEdges[accent][0];
      const int b = accentEdges[accent][1];
      const uint32_t phase = glassPhase(elapsedMs, 2600,
                                        (uint32_t)accent * 370U);
      const float along = 0.5f + orbWave(phase) * 0.30f / 127.0f;
      for (int axis = 0; axis < 3; axis++)
        source[axis] = vertices[a][axis] +
                       (int)((vertices[b][axis] - vertices[a][axis]) * along);
    }
    const uint32_t yaw = glassPhase(elapsedMs, ORB_DIAMOND_ROTATION_MS, 0);
    const uint32_t pitch = (4 << 11) +
        (int)(orbWave(glassPhase(elapsedMs, 11000, 0)) * (2 << 11) / 127.0f);
    const uint32_t roll =
        (int)(orbWave(glassPhase(elapsedMs, 9700, 1900)) * (1 << 11) / 127.0f);
    const int smallerRadius = radiusX < radiusY ? radiusX : radiusY;
    GlassPoint point;
    projectCrystalPoint(&point, centerX, centerY,
                        smallerRadius * 82 / 100, yaw, pitch, roll,
                        source[0], source[1], source[2]);
    const float breath = 0.85f + motion->scale / 500.0f;
    *x = centerX + (point.x - centerX) * breath;
    *y = centerY + (point.y - centerY) * breath;
    *depth = 65.0f + point.depth / 5.0f;
    return;
  }
  if (shape == ORB_SHAPE_CUBE) {
    // Eight corners and four orbs moving on the front-to-back edges.
    static const int points[ORB_COUNT][3] = {
      {-127, -127, -127}, {127, -127, -127},
      { 127,  127, -127}, {-127, 127, -127},
      {-127, -127,  127}, {127, -127,  127},
      { 127,  127,  127}, {-127, 127, 127},
      {-127, -127,    0}, {127, -127,   0},
      { 127,  127,    0}, {-127, 127,   0}
    };
    const int movingZ = index < 8 ? points[index][2] :
                        (int)(orbWave(glassPhase(elapsedMs, 2600,
                                                (uint32_t)(index - 8) * 410U)) *
                              72.0f / 127.0f);
    const uint32_t yaw = glassPhase(elapsedMs, ORB_CUBE_ROTATION_MS, 0);
    const uint32_t pitch = ((yaw * 5) / 7) + (5 << 11);
    const uint32_t roll = ((yaw * 3) / 11) + (2 << 11);
    const int smallerRadius = radiusX < radiusY ? radiusX : radiusY;
    GlassPoint point;
    projectCrystalPoint(&point, centerX, centerY,
                        smallerRadius * 65 / 100, yaw, pitch, roll,
                        points[index][0], points[index][1], movingZ);
    const float breath = 0.85f + motion->scale / 500.0f;
    *x = centerX + (point.x - centerX) * breath;
    *y = centerY + (point.y - centerY) * breath;
    *depth = 65.0f + point.depth / 5.0f;
    return;
  }
  if (shape == ORB_SHAPE_OCTAHEDRON) {
    // Six vertices form the double pyramid; six more orbs travel its edges.
    static const int vertices[6][3] = {
      {0, 127, 0}, {0, -127, 0}, {127, 0, 0},
      {-127, 0, 0}, {0, 0, 127}, {0, 0, -127}
    };
    static const int accentEdges[6][2] = {
      {0, 2}, {0, 4}, {1, 3}, {1, 5}, {2, 5}, {3, 4}
    };
    int source[3];
    if (index < 6) {
      for (int axis = 0; axis < 3; axis++)
        source[axis] = vertices[index][axis];
    } else {
      const int accent = index - 6;
      const int a = accentEdges[accent][0];
      const int b = accentEdges[accent][1];
      const uint32_t accentPhase = glassPhase(elapsedMs, 2600,
                                              (uint32_t)accent * 310U);
      const float along = 0.5f + orbWave(accentPhase) * 0.30f / 127.0f;
      for (int axis = 0; axis < 3; axis++)
        source[axis] = vertices[a][axis] +
                       (int)((vertices[b][axis] - vertices[a][axis]) * along);
    }
    const uint32_t yaw = glassPhase(elapsedMs, ORB_OCTAHEDRON_ROTATION_MS, 0);
    const uint32_t pitch = ((yaw * 4) / 7) + (4 << 11);
    const uint32_t roll = ((yaw * 2) / 9) + (2 << 11);
    const int smallerRadius = radiusX < radiusY ? radiusX : radiusY;
    GlassPoint point;
    projectCrystalPoint(&point, centerX, centerY,
                        smallerRadius * 78 / 100, yaw, pitch, roll,
                        source[0], source[1], source[2]);
    const float breath = 0.85f + motion->scale / 500.0f;
    *x = centerX + (point.x - centerX) * breath;
    *y = centerY + (point.y - centerY) * breath;
    *depth = 65.0f + point.depth / 5.0f;
    return;
  }
  if (shape == ORB_SHAPE_SPHERE) {
    // Three latitude bands of four, circulating independently on one globe.
    const int band = index / 4;
    const int slot = index & 3;
    const int ringRadius = band == 1 ? 127 : 103;
    const int latitude = band == 0 ? -74 : band == 2 ? 74 : 0;
    uint32_t phase = glassPhase(elapsedMs, 2800 + band * 280,
                                (uint32_t)band * 190U);
    if (band == 1)
      phase = 0U - phase;
    phase += (uint32_t)slot * 16384U;
    const int sourceX = (int)(orbWave(phase + 16384) * ringRadius / 127.0f);
    const int sourceY = latitude +
                        (band == 1 ? 0 : (band == 0 ? -1 : 1) *
                         (int)(motion->breath * 6.0f / 127.0f));
    const int sourceZ = (int)(orbWave(phase) * ringRadius / 127.0f);
    const uint32_t yaw = glassPhase(elapsedMs, ORB_SPHERE_ROTATION_MS, 0);
    const uint32_t pitch = ((yaw * 3) / 7) + (4 << 11);
    const uint32_t roll = ((yaw * 2) / 9) + (2 << 11);
    const int smallerRadius = radiusX < radiusY ? radiusX : radiusY;
    GlassPoint point;
    projectCrystalPoint(&point, centerX, centerY,
                        smallerRadius * 77 / 100, yaw, pitch, roll,
                        sourceX, sourceY, sourceZ);
    const float breath = 0.85f + motion->scale / 500.0f;
    *x = centerX + (point.x - centerX) * breath;
    *y = centerY + (point.y - centerY) * breath;
    *depth = 65.0f + point.depth / 5.0f;
    return;
  }

  *x = centerX;
  *y = centerY;
  *depth = 65.0f;
}

static void orbFormationPosition(const OrbFormation *formation, int index,
                                  uint32_t sampleMs, uint32_t animationMs,
                                  const OrbMotion *motion,
                                  int centerX, int centerY, int radiusX,
                                  int radiusY, float *x, float *y,
                                  float *depth, float *opacity) {
  // Trail samples can cross a phase boundary; retain the preceding phase so
  // they follow the path actually traveled instead of stretching to a new one.
  const int previous = formation->cycle > 0 &&
                       sampleMs < formation->phaseStartMs;
  const OrbShape from = previous ? formation->previousFrom : formation->from;
  const OrbShape to = previous ? formation->previousTo : formation->to;
  const uint32_t phaseStartMs = previous ? formation->previousPhaseStartMs :
                                 formation->phaseStartMs;
  const uint32_t morphMs = previous ? formation->previousMorphMs :
                           formation->morphMs;
  float blend = !morphMs || sampleMs <= phaseStartMs ? 0.0f :
                (sampleMs - phaseStartMs) / (float)morphMs;
  if (blend > 1.0f)
    blend = 1.0f;
  blend = blend * blend * (3.0f - 2.0f * blend);
  if (blend <= 0.0f) {
    orbPatternPosition(from, index, animationMs, motion,
                       centerX, centerY, radiusX, radiusY, x, y, depth);
  } else if (blend >= 1.0f) {
    orbPatternPosition(to, index, animationMs, motion,
                       centerX, centerY, radiusX, radiusY, x, y, depth);
  } else {
    float fromX, fromY, fromDepth, toX, toY, toDepth;
    orbPatternPosition(from, index, animationMs, motion,
                       centerX, centerY, radiusX, radiusY,
                       &fromX, &fromY, &fromDepth);
    orbPatternPosition(to, index, animationMs, motion,
                       centerX, centerY, radiusX, radiusY,
                       &toX, &toY, &toDepth);
    *x = fromX + (toX - fromX) * blend;
    *y = fromY + (toY - fromY) * blend;
    *depth = fromDepth + (toDepth - fromDepth) * blend;
  }
  *opacity = 1.0f;
}

static void drawOrbTrailSegment(float oldX, float oldY, float newX, float newY,
                                float oldWidth, float newWidth,
                                int z, uint64_t oldColor, uint64_t newColor) {
  const float dx = newX - oldX;
  const float dy = newY - oldY;
  const float absDx = dx < 0 ? -dx : dx;
  const float absDy = dy < 0 ? -dy : dy;
  const float longer = absDx > absDy ? absDx : absDy;
  const float shorter = absDx > absDy ? absDy : absDx;
  const float length = longer + shorter * 0.375f;
  if (length < 0.01f)
    return;
  const float oldOffsetX = -dy * oldWidth / (2.0f * length);
  const float oldOffsetY = dx * oldWidth / (2.0f * length);
  const float newOffsetX = -dy * newWidth / (2.0f * length);
  const float newOffsetY = dx * newWidth / (2.0f * length);
  gsKit_prim_quad_gouraud(gsGlobal,
                          oldX + oldOffsetX, oldY + oldOffsetY,
                          newX + newOffsetX, newY + newOffsetY,
                          oldX - oldOffsetX, oldY - oldOffsetY,
                          newX - newOffsetX, newY - newOffsetY, z,
                          oldColor, newColor, oldColor, newColor);
}

typedef struct {
  float x, y;
  float offsetX, offsetY;
  float opacity, remaining;
} OrbTrailPoint;

typedef struct {
  float outerWidth, innerWidth;
  uint64_t outerColor, innerColor;
} OrbTrailStyle;

// Outer halo and inner stroke, matching the original trail widths and alphas.
static const struct {
  float baseWidth, extraWidth;
  int baseAlpha, extraAlpha;
} orbTrailBands[] = {{3.0f, 6.0f, 4, 28}, {2.0f, 3.0f, 5, 45}};

static int bindOrbTrailProfile(u32 outerColor, u32 innerColor) {
  if (!orbTrailProfileReady || orbTrailProfileColors[0] != outerColor ||
      orbTrailProfileColors[1] != innerColor) {
    if (orbTrailProfile.Vram)
      gsKit_TexManager_free(gsGlobal, &orbTrailProfile);
    for (int y = 0; y < ORB_TRAIL_PROFILE_HEIGHT; y++) {
      const float remaining = y / (float)(ORB_TRAIL_PROFILE_HEIGHT - 1);
      const float outerWidth = orbTrailBands[0].baseWidth + orbTrailBands[0].extraWidth * remaining;
      const float innerWidth = orbTrailBands[1].baseWidth + orbTrailBands[1].extraWidth * remaining;
      const int outerAlpha = orbTrailBands[0].baseAlpha + (int)(orbTrailBands[0].extraAlpha * remaining);
      const int innerAlpha = orbTrailBands[1].baseAlpha + (int)(orbTrailBands[1].extraAlpha * remaining);
      const int centerAlpha = outerAlpha + innerAlpha;
      // Additive layers can share one texel by combining their RGB contributions.
      u32 centerColor = (u32)centerAlpha << 24;
      for (int shift = 0; shift < 24; shift += 8) {
        const int outer = (outerColor >> shift) & 0xff;
        const int inner = (innerColor >> shift) & 0xff;
        centerColor |= (u32)((outer * outerAlpha + inner * innerAlpha + centerAlpha / 2) /
                            centerAlpha) << shift;
      }
      const u32 edgeColor = outerColor | ((u32)outerAlpha << 24);
      for (int x = 0; x < ORB_TRAIL_PROFILE_WIDTH; x++) {
        const float across = fabsf(2.0f * x / (ORB_TRAIL_PROFILE_WIDTH - 1) - 1.0f);
        orbTrailProfilePixels[y * ORB_TRAIL_PROFILE_WIDTH + x] =
            across * outerWidth <= innerWidth ? centerColor : edgeColor;
      }
    }
    orbTrailProfileColors[0] = outerColor;
    orbTrailProfileColors[1] = innerColor;
    orbTrailProfileReady = 1;
  }
  return bindTextureSafe(gsGlobal, &orbTrailProfile);
}

static void drawOrbTrailRibbonLayer(const OrbTrailPoint *trail, int segments, float scale,
                                    int z, int band, uint64_t tint, int textured) {
  const float uMax = ORB_TRAIL_PROFILE_WIDTH - 1;
  const float vMax = ORB_TRAIL_PROFILE_HEIGHT - 1;
  const float baseWidth = orbTrailBands[band].baseWidth * scale;
  const float extraWidth = orbTrailBands[band].extraWidth * scale;
  const int baseAlpha = textured ? 0x80 : orbTrailBands[band].baseAlpha;
  const int extraAlpha = textured ? 0 : orbTrailBands[band].extraAlpha;
  for (int sample = 1; sample <= segments; sample++) {
    const OrbTrailPoint *newer = &trail[sample - 1];
    const OrbTrailPoint *older = &trail[sample];
    const float dx = newer->x - older->x;
    const float dy = newer->y - older->y;
    if (dx * dx + dy * dy < 0.0001f)
      continue;
    const int oldAlpha = (int)((baseAlpha + (int)(extraAlpha * older->remaining)) * older->opacity);
    const int newAlpha = (int)((baseAlpha + (int)(extraAlpha * newer->remaining)) * newer->opacity);
    if (!oldAlpha && !newAlpha)
      continue;
    const uint64_t oldColor = tint | ((uint64_t)oldAlpha << 24);
    const uint64_t newColor = tint | ((uint64_t)newAlpha << 24);
    const float oldWidth = baseWidth + extraWidth * older->remaining;
    const float newWidth = baseWidth + extraWidth * newer->remaining;
    const float oldX = older->offsetX * oldWidth;
    const float oldY = older->offsetY * oldWidth;
    const float newX = newer->offsetX * newWidth;
    const float newY = newer->offsetY * newWidth;
    if (textured) {
      const float oldV = older->remaining * vMax;
      const float newV = newer->remaining * vMax;
      gsKit_prim_quad_goraud_texture(gsGlobal, &orbTrailProfile,
                                    older->x + oldX, older->y + oldY, 0, oldV,
                                    newer->x + newX, newer->y + newY, 0, newV,
                                    older->x - oldX, older->y - oldY, uMax, oldV,
                                    newer->x - newX, newer->y - newY, uMax, newV, z,
                                    oldColor, newColor, oldColor, newColor);
    } else {
      gsKit_prim_quad_gouraud(gsGlobal,
                              older->x + oldX, older->y + oldY,
                              newer->x + newX, newer->y + newY,
                              older->x - oldX, older->y - oldY,
                              newer->x - newX, newer->y - newY, z,
                              oldColor, newColor, oldColor, newColor);
    }
  }
}

static void drawOrbTrailRibbon(OrbTrailPoint *trail, int segments, float scale, int z,
                               uint64_t outerColor, uint64_t innerColor, int textured) {
  for (int sample = 0; sample <= segments; sample++) {
    const OrbTrailPoint *newer = &trail[sample > 0 ? sample - 1 : sample];
    const OrbTrailPoint *older = &trail[sample < segments ? sample + 1 : sample];
    const float dx = newer->x - older->x;
    const float dy = newer->y - older->y;
    const float length = sqrtf(dx * dx + dy * dy);
    const float halfWidth = 0.5f / (length > 0.5f ? length : 0.5f);
    // Adjacent quads reuse the same offset at their join.
    float offsetX = -dy * halfWidth;
    float offsetY = dx * halfWidth;
    if (sample > 0 && offsetX * newer->offsetX + offsetY * newer->offsetY < 0.0f) {
      // Keep the strip from crossing itself on a sharp reversal.
      offsetX = -offsetX;
      offsetY = -offsetY;
    }
    trail[sample].offsetX = offsetX;
    trail[sample].offsetY = offsetY;
  }
  if (textured) {
    // The profile supplies both RGB and alpha; neutral vertices modulate neither.
    drawOrbTrailRibbonLayer(trail, segments, scale, z, 0, 0x808080U, 1);
  } else {
    drawOrbTrailRibbonLayer(trail, segments, scale, z, 0, outerColor, 0);
    drawOrbTrailRibbonLayer(trail, segments, scale, z, 1, innerColor, 0);
  }
}

static int sampleBreakupTrail(uint32_t *ages, uint32_t breakupAge, uint32_t historyMs) {
  // The points behind the head stay on a grid anchored to the breakup time.
  const uint32_t remainder = breakupAge % ORB_BREAKUP_TRAIL_STEP_MS;
  uint32_t age = remainder ? remainder : ORB_BREAKUP_TRAIL_STEP_MS;
  int end = 1;
  while (age < historyMs) {
    ages[end++] = age;
    age += ORB_BREAKUP_TRAIL_STEP_MS;
  }
  ages[end] = historyMs;
  return end;
}

// Fade both width and light along the stroke so a formation reads as an orb
// afterimage rather than a solid bar joining two points.
static void drawOrbTailStroke(float x1, float y1, float x2, float y2,
                              float extent, float width, int alpha, int z) {
  if (extent <= 0.0f || alpha <= 0)
    return;
  if (extent > 1.0f)
    extent = 1.0f;
  const float tipX = x1 + (x2 - x1) * extent;
  const float tipY = y1 + (y2 - y1) * extent;
  for (int piece = 0; piece < 4; piece++) {
    const float from = piece / 4.0f;
    const float to = (piece + 1) / 4.0f;
    const float fromFade = (1.0f - from) * (1.0f - from);
    const float toFade = (1.0f - to) * (1.0f - to);
    const float ax = x1 + (tipX - x1) * from;
    const float ay = y1 + (tipY - y1) * from;
    const float bx = x1 + (tipX - x1) * to;
    const float by = y1 + (tipY - y1) * to;
    drawOrbTrailSegment(ax, ay, bx, by,
                        (width + 4.0f) * fromFade,
                        (width + 4.0f) * toFade, z,
                        orbLightColor(0x40, 0x78, 0xC8,
                                      (int)(alpha * fromFade * 0.45f),
                                      ORBS_COLOR_PART_TAILS),
                        orbLightColor(0x40, 0x78, 0xC8,
                                      (int)(alpha * toFade * 0.45f),
                                      ORBS_COLOR_PART_TAILS));
    drawOrbTrailSegment(ax, ay, bx, by,
                        width * fromFade, width * toFade, z,
                        orbLightColor(0xA0, 0xD8, 0xFF,
                                      (int)(alpha * fromFade),
                                      ORBS_COLOR_PART_TAILS),
                        orbLightColor(0xA0, 0xD8, 0xFF,
                                      (int)(alpha * toFade),
                                      ORBS_COLOR_PART_TAILS));
  }
}

// Keep the stronger, continuous stroke only for the LUNA wordmark.
static void drawOrbLogoStroke(float x1, float y1, float x2, float y2,
                               float extent, float width, int alpha, int z) {
  if (extent <= 0.0f || alpha <= 0)
    return;
  if (extent > 1.0f)
    extent = 1.0f;
  const float tipX = x1 + (x2 - x1) * extent;
  const float tipY = y1 + (y2 - y1) * extent;
  drawOrbTrailSegment(x1, y1, tipX, tipY, width + 4.0f, width + 2.0f, z,
                      orbLightColor(0x40, 0x78, 0xC8, alpha / 2,
                                    ORBS_COLOR_PART_TAILS),
                      orbLightColor(0x40, 0x78, 0xC8, alpha / 3,
                                    ORBS_COLOR_PART_TAILS));
  drawOrbTrailSegment(x1, y1, tipX, tipY, width, width * 0.65f, z,
                      orbLightColor(0xA0, 0xD8, 0xFF, alpha,
                                    ORBS_COLOR_PART_TAILS),
                      orbLightColor(0xE0, 0xF0, 0xFF, alpha / 2,
                                    ORBS_COLOR_PART_TAILS));
}

static void drawOrbCurvedGuides(OrbShape shape, float extent,
                                int centerX, int centerY, int radiusX,
                                int radiusY, uint32_t animationMs,
                                const OrbMotion *motion, int z, int alpha) {
  if (shape == ORB_SHAPE_SKULL) {
    // Moving, fading strokes follow each light instead of a fixed skull guide.
    for (int index = 0; index < ORB_COUNT; index++) {
      int ring;
      uint32_t phase;
      orbSkullLightPath(index, animationMs, &ring, &phase);
      GlassPoint a;
      orbCurvedShapePoint(&a, shape, ring, phase, animationMs, motion,
                          centerX, centerY, radiusX, radiusY);
      const uint32_t historyMs = index < 6 ? 650U : index < 10 ? 600U :
                                 index == 10 ? 650U : 900U;
      for (int step = 1; step <= 12; step++) {
        const uint32_t age = (uint32_t)(step * historyMs * extent / 12.0f);
        const uint32_t sampleMs = animationMs > age ? animationMs - age : 0;
        orbSkullLightPath(index, sampleMs, &ring, &phase);
        GlassPoint b;
        orbCurvedShapePoint(&b, shape, ring, phase, sampleMs, motion,
                            centerX, centerY, radiusX, radiusY);
        const float headFade = (13 - step) / 12.0f;
        const float tailFade = (12 - step) / 12.0f;
        drawOrbTrailSegment(a.x, a.y, b.x, b.y,
                            6.0f * headFade, 6.0f * tailFade, z,
                            orbLightColor(0x40, 0x78, 0xC8,
                                          (int)(alpha * headFade * 0.45f),
                                          ORBS_COLOR_PART_TAILS),
                            orbLightColor(0x40, 0x78, 0xC8,
                                          (int)(alpha * tailFade * 0.45f),
                                          ORBS_COLOR_PART_TAILS));
        drawOrbTrailSegment(a.x, a.y, b.x, b.y,
                            2.5f * headFade, 2.5f * tailFade, z,
                            orbLightColor(0xA0, 0xD8, 0xFF,
                                          (int)(alpha * headFade),
                                          ORBS_COLOR_PART_TAILS),
                            orbLightColor(0xA0, 0xD8, 0xFF,
                                          (int)(alpha * tailFade),
                                          ORBS_COLOR_PART_TAILS));
        a = b;
      }
    }
    return;
  }
  const int steps = 16;
  for (int ring = 0; ring < 3; ring++) {
    GlassPoint a;
    orbCurvedShapePoint(&a, shape, ring, 0, animationMs, motion,
                        centerX, centerY, radiusX, radiusY);
    for (int step = 1; step <= steps; step++) {
      GlassPoint b;
      orbCurvedShapePoint(&b, shape, ring, (uint32_t)step * 65536U / steps,
                          animationMs, motion, centerX, centerY, radiusX, radiusY);
      int edgeAlpha = (int)(alpha *
                            (0.55f + (a.depth + b.depth + 254) / 800.0f));
      if (edgeAlpha > 0x50)
        edgeAlpha = 0x50;
      drawOrbTailStroke(a.x, a.y, b.x, b.y, extent * steps - (step - 1),
                        2.5f, edgeAlpha, z);
      a = b;
    }
  }
}

static int orbGalaxyStrokeAlpha(uint32_t pulse, float along, int alpha) {
  const uint32_t phase = pulse - (uint32_t)(along * 65536.0f);
  const float crest = (127.0f + orbWave(phase)) / 254.0f;
  return (int)(alpha * (0.25f + 0.75f * crest * crest) * (1.0f - 0.55f * along * along));
}

static void drawOrbGalaxyGuides(int centerX, int centerY, int radiusX, int radiusY,
                               uint32_t animationMs, const OrbMotion *motion, int z, int alpha) {
  const int steps = 20;
  const uint32_t rotation = glassPhase(animationMs, ORB_GALAXY_ROTATION_MS, 0);
  const uint32_t pulse = glassPhase(animationMs, 1600, 0);
  const float corePulse = (127.0f + orbWave(pulse)) / 254.0f;
  const float coreRadius = radiusX * (0.11f + 0.08f * corePulse);
  drawOrbGlowDisc(centerX, centerY, coreRadius, z,
                  orbLightColor(0x9C, 0x6C, 0xFF, alpha * 2 / 3, ORBS_COLOR_PART_ORBS),
                  orbLightColor(0x9C, 0x6C, 0xFF, 0, ORBS_COLOR_PART_ORBS));
  drawOrbGlowDisc(centerX, centerY, coreRadius * 0.40f, z,
                  orbLightColor(0xE8, 0xEC, 0xFF, alpha, ORBS_COLOR_PART_ORBS),
                  orbLightColor(0xE8, 0xEC, 0xFF, 0, ORBS_COLOR_PART_ORBS));
  for (int arm = 0; arm < 2; arm++) {
    const uint32_t armPulse = pulse + (uint32_t)arm * 32768U;
    const int red = arm ? 0x88 : 0x42;
    const int green = arm ? 0x66 : 0xA8;
    GlassPoint a = orbGalaxyPoint(arm, 0, rotation, motion, centerX, centerY, radiusX, radiusY);
    int previousAlpha = orbGalaxyStrokeAlpha(armPulse, 0, alpha);
    for (int step = 1; step <= steps; step++) {
      const float along = step / (float)steps;
      const GlassPoint b = orbGalaxyPoint(arm, along, rotation, motion, centerX, centerY, radiusX, radiusY);
      const int nextAlpha = orbGalaxyStrokeAlpha(armPulse, along, alpha);
      drawOrbTrailSegment(a.x, a.y, b.x, b.y, 6.0f, 6.0f, z,
                          orbLightColor(red, green, 0xEF, previousAlpha * 2 / 3, ORBS_COLOR_PART_TAILS),
                          orbLightColor(red, green, 0xEF, nextAlpha * 2 / 3, ORBS_COLOR_PART_TAILS));
      drawOrbTrailSegment(a.x, a.y, b.x, b.y, 2.3f, 2.3f, z,
                          orbLightColor(0xBC, 0xE8, 0xFF, previousAlpha, ORBS_COLOR_PART_TAILS),
                          orbLightColor(0xBC, 0xE8, 0xFF, nextAlpha, ORBS_COLOR_PART_TAILS));
      a = b;
      previousAlpha = nextAlpha;
    }
  }
}

static void drawOrbRippleGuides(int centerX, int centerY, int radiusX, int radiusY,
                               uint32_t animationMs, int z, int alpha) {
  const int steps = 24;
  const uint32_t rotation = glassPhase(animationMs, 14800, 0);
  const uint32_t wavePhase = glassPhase(animationMs, ORB_RIPPLE_PERIOD_MS, 0);
  const uint64_t crest = orbLightColor(0xA0, 0xEC, 0xFF, alpha * 3 / 4, ORBS_COLOR_PART_TAILS);
  const uint64_t glow = orbLightColor(0x38, 0x94, 0xF8, alpha / 2, ORBS_COLOR_PART_TAILS);
  GlassPoint a = orbRipplePoint(0, animationMs, rotation, centerX, centerY, radiusX, radiusY);
  for (int step = 1; step <= steps; step++) {
    const GlassPoint b = orbRipplePoint(step / (float)steps, animationMs, rotation,
                                      centerX, centerY, radiusX, radiusY);
    drawOrbTrailSegment(a.x, a.y, b.x, b.y, 6.0f, 6.0f, z, glow, glow);
    drawOrbTrailSegment(a.x, a.y, b.x, b.y, 2.3f, 2.3f, z, crest, crest);
    a = b;
  }
  // Expanding echoes fade to zero before their radii wrap back to the center.
  for (int echo = 0; echo < 2; echo++) {
    const uint32_t phase = (wavePhase + (uint32_t)echo * 32768U) & 65535U;
    const float age = phase / 65536.0f;
    const float envelope = orbWave(phase / 2U) / 127.0f;
    const int strength = (int)(alpha * 0.58f * envelope * envelope * (1.0f - age));
    if (!strength)
      continue;
    const float radius = 0.18f + 1.04f * age;
    const float width = 3.8f - 2.3f * age;
    const uint64_t color = orbLightColor(0x54, 0xAC, 0xFF, strength, ORBS_COLOR_PART_TAILS);
    a = orbEllipsePoint(centerX, centerY, radiusX, radiusY, 0, radius, 0.72f);
    for (int step = 1; step <= steps; step++) {
      const GlassPoint b = orbEllipsePoint(centerX, centerY, radiusX, radiusY,
                                          (uint32_t)step * 65536U / steps, radius, 0.72f);
      drawOrbTrailSegment(a.x, a.y, b.x, b.y, width, width, z, color, color);
      a = b;
    }
  }
}

static void drawOrbFormationEdges(OrbShape shape, float extent,
                                   int centerX, int centerY, int radiusX,
                                   int radiusY, uint32_t animationMs,
                                   const OrbMotion *motion, int z, int alpha) {
  static const int cubeEdges[][2] = {
    {0, 1}, {1, 2}, {2, 3}, {3, 0},
    {4, 5}, {5, 6}, {6, 7}, {7, 4},
    {0, 8}, {8, 4}, {1, 9}, {9, 5},
    {2, 10}, {10, 6}, {3, 11}, {11, 7}
  };
  static const int octaEdges[][2] = {
    {0, 2}, {0, 3}, {0, 4}, {0, 5},
    {1, 2}, {1, 3}, {1, 4}, {1, 5},
    {2, 4}, {4, 3}, {3, 5}, {5, 2}
  };
  static const int diamondEdges[][2] = {
    {0, 1}, {1, 2}, {2, 3}, {3, 0},
    {4, 5}, {5, 6}, {6, 7}, {7, 4},
    {0, 4}, {0, 7}, {1, 4}, {1, 5},
    {2, 5}, {2, 6}, {3, 6}, {3, 7},
    {4, 8}, {5, 8}, {6, 8}, {7, 8}
  };
  if (extent <= 0.0f || shape == ORB_SHAPE_PLAYTIME ||
      shape == ORB_SHAPE_SPHERE || shape == ORB_SHAPE_LUNA)
    return;
  if (shape == ORB_SHAPE_SPIRAL_GALAXY) {
    if (alpha > 0)
      drawOrbGalaxyGuides(centerX, centerY, radiusX, radiusY, animationMs, motion, z, alpha);
    return;
  }
  if (shape == ORB_SHAPE_RIPPLE) {
    if (alpha > 0)
      drawOrbRippleGuides(centerX, centerY, radiusX, radiusY, animationMs, z, alpha);
    return;
  }
  if (shape == ORB_SHAPE_SKULL || shape == ORB_SHAPE_ATOM) {
    drawOrbCurvedGuides(shape, extent, centerX, centerY, radiusX, radiusY,
                        animationMs, motion, z, alpha);
    return;
  }
  if (shape == ORB_SHAPE_IRON_CROSS) {
    // Keep the corners intact as lights circulate across the edge interiors.
    GlassPoint a;
    orbIronCrossCorner(&a, 0, animationMs, motion, centerX, centerY,
                        radiusX, radiusY);
    for (int i = 1; i <= ORB_COUNT; i++) {
      GlassPoint b;
      orbIronCrossCorner(&b, i % ORB_COUNT, animationMs, motion,
                          centerX, centerY, radiusX, radiusY);
      drawOrbTailStroke(a.x, a.y, b.x, b.y, extent, 3.5f, alpha, z);
      a = b;
    }
    return;
  }
  float x[ORB_COUNT], y[ORB_COUNT], depth;
  for (int i = 0; i < ORB_COUNT; i++)
    orbPatternPosition(shape, i, animationMs, motion, centerX, centerY,
                       radiusX, radiusY, &x[i], &y[i], &depth);
  const int (*edges)[2] = shape == ORB_SHAPE_DIAMOND ? diamondEdges :
                          shape == ORB_SHAPE_CUBE ? cubeEdges : octaEdges;
  const int edgeCount = shape == ORB_SHAPE_CUBE ?
                         (int)(sizeof(cubeEdges) / sizeof(cubeEdges[0])) :
                         shape == ORB_SHAPE_DIAMOND ?
                         (int)(sizeof(diamondEdges) / sizeof(diamondEdges[0])) :
                         (int)(sizeof(octaEdges) / sizeof(octaEdges[0]));
  for (int i = 0; i < edgeCount; i++) {
    const int a = edges[i][0], b = edges[i][1];
    drawOrbTailStroke(x[a], y[a], x[b], y[b], extent, 3.5f, alpha, z);
  }
}

static void orbSphereGuidePoint(GlassPoint *point, int ring, int step,
                                 int centerX, int centerY, int size,
                                 uint32_t yaw, uint32_t pitch, uint32_t roll) {
  const uint32_t angle = (uint32_t)step * 4096U;
  const int sine = (int)orbWave(angle);
  const int cosine = (int)orbWave(angle + 16384);
  projectCrystalPoint(point, centerX, centerY, size, yaw, pitch, roll,
                      ring == 0 ? cosine : 0,
                      ring == 0 ? 0 : sine,
                      ring == 0 ? sine : cosine);
}

static void drawOrbSphereGuides(int centerX, int centerY, int radiusX,
                                 int radiusY, uint32_t animationMs,
                                 const OrbMotion *motion, int z, int alpha,
                                 float extent) {
  const uint32_t yaw = glassPhase(animationMs, ORB_SPHERE_ROTATION_MS, 0);
  const uint32_t pitch = ((yaw * 3) / 7) + (4 << 11);
  const uint32_t roll = ((yaw * 2) / 9) + (2 << 11);
  const int smallerRadius = radiusX < radiusY ? radiusX : radiusY;
  const int size = smallerRadius * 77 / 100;
  const float breath = 0.85f + motion->scale / 500.0f;
  for (int ring = 0; ring < 2; ring++) {
    GlassPoint a;
    orbSphereGuidePoint(&a, ring, 0, centerX, centerY, size,
                        yaw, pitch, roll);
    for (int step = 1; step <= 16; step++) {
      GlassPoint b;
      orbSphereGuidePoint(&b, ring, step, centerX, centerY, size,
                          yaw, pitch, roll);
      int edgeAlpha = (int)(alpha *
                            (0.55f + (a.depth + b.depth + 254) / 800.0f));
      if (edgeAlpha > 0x50)
        edgeAlpha = 0x50;
      float sectionExtent = extent * 16.0f - (step - 1);
      drawOrbTailStroke(centerX + (a.x - centerX) * breath,
                        centerY + (a.y - centerY) * breath,
                        centerX + (b.x - centerX) * breath,
                        centerY + (b.y - centerY) * breath,
                        sectionExtent, 3.0f, edgeAlpha, z);
      a = b;
    }
  }
}

static void drawOrbLogoWordmark(int centerX, int centerY, float scale,
                                 int z, int alpha, float extent) {
  const float left = centerX - 355.0f * scale;
  const float top = centerY - 54.5f * scale;
  for (int i = 0; i < ORB_COUNT; i++) {
    const OrbLogoStroke *stroke = &orbLogoStrokes[i];
    const float x1 = left + stroke->x1 * scale;
    const float y1 = top + stroke->y1 * scale;
    const float x2 = left + stroke->x2 * scale;
    const float y2 = top + stroke->y2 * scale;
    const float width = 11.0f * scale;
    if (stroke->x2 - stroke->x1 > stroke->y2 - stroke->y1)
      drawOrbLogoStroke(x1, (y1 + y2) * 0.5f,
                        x2, (y1 + y2) * 0.5f, extent, width, alpha, z);
    else
      drawOrbLogoStroke((x1 + x2) * 0.5f, y1,
                        (x1 + x2) * 0.5f, y2, extent, width, alpha, z);
  }
}

// The retail OSDSYS menu uses seven lights on a single clock-driven 3D ring.
// Seconds give each light 21..27 laps per minute, while minutes turn the ring
// 1100 times per hour. The second hand spins the whole ring, the hour hand
// sets its tilt, and the minute hand sets its size.
static void originalOrbPoint(int index, uint32_t now,
                             int centerX, int centerY, int radiusX,
                             int radiusY, float *x, float *y, float *depth) {
  const uint32_t elapsed = now >= originalClockAnchorMs ?
                           now - originalClockAnchorMs : 0;
  const uint64_t clockMs = (uint64_t)originalClockStartMs + elapsed;
  const uint32_t secondsPhase = (uint32_t)(((clockMs % 60000U) << 16) / 60000U);
  const uint32_t minutePhase = (uint32_t)(((clockMs % 3600000U) *
                                           1100U * 65536U) / 3600000U);
  const uint32_t hourPhase = (uint32_t)(((clockMs % 43200000U) << 16) /
                                        43200000U);
  const uint32_t phase = secondsPhase * (uint32_t)(index + 21);
  const float orbitSine = orbWave(phase) / 127.0f;
  const float orbitCosine = orbWave(phase + 16384U) / 127.0f;
  // RotY(second), RotZ(180), RotY(minute*1100) reduce to this phase for
  // the translated point. The ROM eases the second angle toward the clock;
  // sampling it directly keeps this stateless trail path continuous.
  const uint32_t ringPhase = secondsPhase - minutePhase;
  const float tumbleSine = orbWave(ringPhase) / 127.0f;
  const float tumbleCosine = orbWave(ringPhase + 16384U) / 127.0f;
  const float tiltSine = orbWave(hourPhase) / 127.0f;
  const float tiltCosine = orbWave(hourPhase + 16384U) / 127.0f;
  const float side = orbitSine * tumbleSine;
  const float forward = orbitSine * tumbleCosine;
  const float up = -orbitCosine;
  const float radius = (10.0f + 7.25f *
                       (clockMs % 3600000U) / 3600000.0f) / 13.625f;
  const float perspective = 1.0f + forward * 0.23f;
  *x = centerX + (side * tiltCosine - up * tiltSine) *
                   radiusX * radius / perspective;
  *y = centerY + (side * tiltSine + up * tiltCosine) *
                   radiusY * radius / perspective;
  *depth = forward;

  // The first menu entry scatters the lights across the screen before they
  // settle. Use the same fade window as the ROM's 128-frame entry.
  const float progress = elapsed >= 2135U ? 1.0f : elapsed / 2135.0f;
  const float scatter = 1.0f - progress * progress * (3.0f - 2.0f * progress);
  const uint32_t scatterPhase = originalScatterPhase + (uint32_t)index * 9362U;
  *x += orbWave(scatterPhase + 16384U) / 127.0f * radiusX * 1.6f * scatter;
  *y += orbWave(scatterPhase) / 127.0f * radiusY * 1.3f * scatter;
}

static void drawOriginalOrbDisc(float x, float y, float radiusX,
                                float radiusY, int z, uint64_t centerColor,
                                uint64_t edgeColor) {
  for (int i = 0; i < 16; i++) {
    const uint32_t phase = (uint32_t)i * 4096U;
    const uint32_t next = phase + 4096U;
    gsKit_prim_triangle_gouraud(gsGlobal, x, y,
        x + orbWave(phase + 16384U) * radiusX / 127.0f,
        y + orbWave(phase) * radiusY / 127.0f,
        x + orbWave(next + 16384U) * radiusX / 127.0f,
        y + orbWave(next) * radiusY / 127.0f,
        z, centerColor, edgeColor, edgeColor);
  }
}

static void drawOriginalMask(GSTEXTURE *texture, float x, float y,
                             float radiusX, float radiusY, int z,
                             int red, int green, int blue, int alpha) {
  if (alpha <= 0)
    return;
  if (alpha > 0x80)
    alpha = 0x80;
  if (!bindTextureSafe(gsGlobal, texture))
    return;
  gsKit_prim_sprite_texture(gsGlobal, texture,
                            x - radiusX, y - radiusY, 0.0f, 0.0f,
                            x + radiusX, y + radiusY, 63.0f, 63.0f, z,
                            GS_SETREG_RGBA(red, green, blue, alpha));
}

static void drawOriginalOrbSprite(float x, float y, float size, int z,
                                  int red, int green, int blue, float opacity,
                                  int softenMasks) {
  const float haloX = 30.0f * size;
  const float haloY = 15.0f * size;
  const int haloAlpha = (int)(0x3c * opacity);
  const int coreAlpha = (int)(0x80 * opacity);
  int coreRed = 0x80, coreGreen = 0x80, coreBlue = 0x80;
  orbTintColor(&red, &green, &blue, ORBS_COLOR_PART_ORBS);
  orbTintColor(&coreRed, &coreGreen, &coreBlue, ORBS_COLOR_PART_ORBS);
  // Other orb backgrounds approximate the ROM's softness within the mask.
  // System Configuration now has the real scene-wide five-pass blur, so
  // draw its halo once at the source alpha and let that postprocess soften it.
  static const int offsets[4][2] = {{-2, 0}, {2, 0}, {0, -2}, {0, 2}};
  for (int tap = 0; softenMasks && tap < 4; tap++)
    drawOriginalMask(&originalHaloTexture, x + offsets[tap][0] * size,
                     y + offsets[tap][1] * size, haloX * 1.05f,
                     haloY * 1.05f, z, red, green, blue, haloAlpha / 10);
  drawOriginalMask(&originalHaloTexture, x, y, haloX, haloY,
                   z, red, green, blue, softenMasks ? haloAlpha * 3 / 4 : haloAlpha);
  drawOriginalMask(&originalCoreTexture, x, y, 4.5f * size, 2.25f * size,
                   z, coreRed, coreGreen, coreBlue, coreAlpha);
}

static void systemConfigOrbRotations(SystemConfigOrbScene *scene, uint64_t clockMs) {
  // All seven lights sample the same ring at the same 44 instants.
  for (int segment = 0; segment <= ORIGINAL_TRAIL_SEGMENTS; segment++) {
    uint32_t age = (uint32_t)segment * ORIGINAL_TRAIL_STEP_MS;
    if (age > scene->elapsedMs) age = scene->elapsedMs;
    const uint32_t spin = (uint16_t)systemConfigSpin -
                           (uint32_t)((uint64_t)age * 65536U / 60000U);
    const uint32_t tilt = (uint16_t)systemConfigTilt -
                           (uint32_t)((uint64_t)age * 65536U / 43200000U);
    scene->rotation[segment] = ps2MenuOrbRotation(clockMs - age, tilt, spin);
  }
}

static void systemConfigOrbPoint(const SystemConfigOrbScene *scene,
                                 int index, int segment,
                                 float *x, float *y, float *depth) {
  float wx, wy, wz;
  ps2MenuOrbPosition(&scene->rotation[segment], index, scene->radius, &wx, &wy, &wz);
  ps2MenuCamera(&wx, &wy, &wz, 0);
  ps2MenuProject(wx, wy, wz, gsGlobal->Width, gsGlobal->Height, x, y);
  // The shared sprite renderer's size becomes exactly 103 / camera Z.
  *depth = (wz / 103.0f - 1.0f) / 0.23f;
}

static void drawOriginalOrbs(int centerX, int centerY, int radiusX,
                              int radiusY, uint32_t now, int trailZ,
                              int forceBiosMasks, const SystemConfigOrbScene *scene) {
  static const int entryColor[ORB_ORBIT_COUNT][3] = {
      {0x00, 0x00, 0x80}, {0x00, 0x80, 0x00},
      {0x00, 0x80, 0x80}, {0x80, 0x00, 0x00},
      {0x80, 0x00, 0x44}, {0x80, 0x44, 0x00},
      {0x80, 0x80, 0x80}};
  const uint32_t elapsed = scene ? scene->elapsedMs : now >= originalClockAnchorMs ?
                           now - originalClockAnchorMs : 0;
  const float entry = scene || elapsed >= 2135U ? 0.0f :
                      1.0f - elapsed / 2135.0f;
  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 2, 0, 1, 0), 0);
  for (int i = 0; i < ORB_ORBIT_COUNT; i++) {
    const int red = (int)(0x30 + (entryColor[i][0] - 0x30) * entry);
    const int green = (int)(0x62 + (entryColor[i][1] - 0x62) * entry);
    const int blue = (int)(0x80 + (entryColor[i][2] - 0x80) * entry);
    int tailRed = red, tailGreen = green, tailBlue = blue;
    orbTintColor(&tailRed, &tailGreen, &tailBlue, ORBS_COLOR_PART_TAILS);
    float headX, headY, headDepth;
    if (scene)
      systemConfigOrbPoint(scene, i, 0, &headX, &headY, &headDepth);
    else
      originalOrbPoint(i, now, centerX, centerY, radiusX, radiusY,
                       &headX, &headY, &headDepth);
    float newerX = headX, newerY = headY;
    for (int segment = 1; segment <= ORIGINAL_TRAIL_SEGMENTS; segment++) {
      float olderX, olderY, olderDepth;
      if (scene)
        systemConfigOrbPoint(scene, i, segment, &olderX, &olderY, &olderDepth);
      else {
        const uint32_t age = (uint32_t)segment * ORIGINAL_TRAIL_STEP_MS;
        const uint32_t sampleNow = age < elapsed ? now - age : originalClockAnchorMs;
        originalOrbPoint(i, sampleNow, centerX, centerY, radiusX, radiusY,
                         &olderX, &olderY, &olderDepth);
      }
      const float oldFade = segment < ORIGINAL_TRAIL_SEGMENTS ?
                            1.0f - segment / (float)ORIGINAL_TRAIL_SEGMENTS : 0.0f;
      const float newFade = 1.0f - (segment - 1) / (float)ORIGINAL_TRAIL_SEGMENTS;
      const int oldRed = (int)(tailRed * oldFade * oldFade * oldFade * oldFade);
      const int oldGreen = (int)(tailGreen * oldFade * oldFade);
      const int oldBlue = (int)(tailBlue * oldFade);
      const int newRed = (int)(tailRed * newFade * newFade * newFade * newFade);
      const int newGreen = (int)(tailGreen * newFade * newFade);
      const int newBlue = (int)(tailBlue * newFade);
      drawOrbTrailSegment(olderX, olderY, newerX, newerY,
                          1.2f, 1.6f, trailZ,
                          GS_SETREG_RGBA(oldRed, oldGreen, oldBlue,
                                          (int)(0x40 * oldFade)),
                          GS_SETREG_RGBA(newRed, newGreen, newBlue,
                                          (int)(0x40 * newFade)));
      newerX = olderX;
      newerY = olderY;
    }
    const float size = 1.0f / (1.0f + headDepth * 0.23f);
    if ((forceBiosMasks || ambientOrbsAppearance == ORBS_APPEARANCE_PS2_ORIGINAL) &&
        originalMasksLoaded) {
      drawOriginalOrbSprite(headX, headY, size, trailZ + 1,
                            red, green, blue, 1.0f, scene == NULL);
    } else {
      drawOriginalOrbDisc(headX, headY, 30.0f * size, 15.0f * size,
                           trailZ + 1,
                           orbLightColor(red, green, blue, 0x3C,
                                         ORBS_COLOR_PART_ORBS),
                           orbLightColor(red, green, blue, 0,
                                         ORBS_COLOR_PART_ORBS));
      drawOriginalOrbDisc(headX, headY, 4.5f * size, 2.25f * size,
                           trailZ + 1,
                           orbLightColor(0x80, 0x80, 0x80, 0x80,
                                         ORBS_COLOR_PART_ORBS),
                           orbLightColor(0x80, 0x80, 0x80, 0,
                                         ORBS_COLOR_PART_ORBS));
    }
  }
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
}

static void drawAmbientOrbs(int centerX, int centerY, int radiusX, int radiusY,
                               uint32_t elapsedMs, uint32_t formationMs,
                               uint32_t movementMs, int formationSpeed,
                               int movementSpeed, int glowScale, int trailZ,
                               int formationMode) {
  orbBackgroundColorsActive = formationMode == 0;
  if (formationMode != 2 && ambientOrbsTheme == ORBS_THEME_PS2_ORIGINAL) {
    drawOriginalOrbs(centerX, centerY, radiusX, radiusY,
                     backgroundStartMs + elapsedMs, trailZ, 0, NULL);
    return;
  }
  OrbFormation *formation = orbFormationAt(formationMs, formationMode);
  const float selectionPulse = orbSelectionPulse(elapsedMs);
  float blend = !formation->morphMs || formationMs <= formation->phaseStartMs ?
                0.0f : (formationMs - formation->phaseStartMs) /
                         (float)formation->morphMs;
  if (blend > 1.0f)
    blend = 1.0f;
  blend = blend * blend * (3.0f - 2.0f * blend);
  const float playtimeWeight =
      (formation->from == ORB_SHAPE_PLAYTIME ? 1.0f - blend : 0.0f) +
      (formation->to == ORB_SHAPE_PLAYTIME ? blend : 0.0f);
  const int breakingUp = formationMode != 2 &&
                         ambientOrbsAppearance != ORBS_APPEARANCE_PS2_ORIGINAL &&
                         formation->from != ORB_SHAPE_PLAYTIME && formation->to == ORB_SHAPE_PLAYTIME;
  const uint32_t breakupAge = breakingUp && formationMs > formation->phaseStartMs ?
                              formationMs - formation->phaseStartMs : 0;
  const int anchoredTrail = breakingUp && breakupAge <= ORB_PLAYTIME_TRAIL_MS + formation->morphMs;
  int trailSegments = ORB_TRAIL_SEGMENTS +
      (int)((ORB_PLAYTIME_TRAIL_SEGMENTS - ORB_TRAIL_SEGMENTS) * playtimeWeight + 0.5f);
  const uint32_t trailStepMs = ORB_TRAIL_STEP_MS +
      (uint32_t)((ORB_PLAYTIME_TRAIL_STEP_MS - ORB_TRAIL_STEP_MS) *
                 playtimeWeight);
  uint32_t trailHistoryMs = trailSegments * trailStepMs;
  uint32_t trailAges[ORB_TRAIL_SAMPLE_CAPACITY] = {0};
  if (anchoredTrail) {
    const float segmentCount = ORB_TRAIL_SEGMENTS +
        (ORB_PLAYTIME_TRAIL_SEGMENTS - ORB_TRAIL_SEGMENTS) * playtimeWeight;
    const float stepMs = ORB_TRAIL_STEP_MS +
        (ORB_PLAYTIME_TRAIL_STEP_MS - ORB_TRAIL_STEP_MS) * playtimeWeight;
    trailHistoryMs = (uint32_t)(segmentCount * stepMs);
    trailSegments = sampleBreakupTrail(trailAges, breakupAge / formationSpeed, trailHistoryMs);
  } else {
    for (int sample = 1; sample <= trailSegments; sample++)
      trailAges[sample] = sample * trailStepMs;
  }
  u32 outerTrailColor = 0, innerTrailColor = 0;
  int trailProfileBound = 0;
  OrbMotion motion[ORB_TRAIL_SAMPLE_CAPACITY];
  uint32_t animationTime[ORB_TRAIL_SAMPLE_CAPACITY];
  uint32_t formationTime[ORB_TRAIL_SAMPLE_CAPACITY];
  const OrbTrailSample *cachedSamples[ORB_TRAIL_SAMPLE_CAPACITY] = {0};
  float positionsX[ORB_COUNT], positionsY[ORB_COUNT];
  float depths[ORB_COUNT], opacities[ORB_COUNT];
  if (anchoredTrail) {
    outerTrailColor = orbLightColor(0x40, 0x78, 0xC8, 0, ORBS_COLOR_PART_TAILS);
    innerTrailColor = orbLightColor(0xA0, 0xD8, 0xFF, 0, ORBS_COLOR_PART_TAILS);
    trailProfileBound = bindOrbTrailProfile(outerTrailColor, innerTrailColor);
    const int viewport[] = {centerX, centerY, radiusX, radiusY, gsGlobal->Width, gsGlobal->Height};
    if (memcmp(&orbTrailCache.formation, formation, sizeof(*formation)) ||
        memcmp(orbTrailCache.viewport, viewport, sizeof(viewport))) {
      memcpy(&orbTrailCache.formation, formation, sizeof(*formation));
      memcpy(orbTrailCache.viewport, viewport, sizeof(viewport));
      for (int slot = 0; slot < ORB_TRAIL_SAMPLE_CAPACITY; slot++)
        orbTrailCache.samples[slot].formationMs = 0;
    }
  }
  for (int sample = 0; sample <= trailSegments; sample++) {
    const uint32_t age = trailAges[sample];
    const uint32_t sampleMs = elapsedMs > age ? elapsedMs - age : 0;
    const uint32_t movementAge = age * movementSpeed;
    const uint32_t sampleMovementMs = movementMs > movementAge ?
                                      movementMs - movementAge : 0;
    const uint32_t formationAge = age * formationSpeed;
    formationTime[sample] = formationMs > formationAge ? formationMs - formationAge : 0;
    animationTime[sample] = orbAnimationMs(sampleMs, sampleMovementMs);
    if (anchoredTrail && sample > 0 && sample < trailSegments && formationTime[sample] > 0) {
      // Only the interior samples are on the fixed grid. Include animation time
      // in the key because title selection can change the sampled path.
      const uint32_t tick = formationTime[sample] / (ORB_BREAKUP_TRAIL_STEP_MS * formationSpeed);
      OrbTrailSample *cached = &orbTrailCache.samples[tick % ORB_TRAIL_SAMPLE_CAPACITY];
      if (cached->formationMs != formationTime[sample] || cached->animationMs != animationTime[sample]) {
        cached->formationMs = formationTime[sample];
        cached->animationMs = animationTime[sample];
        const OrbMotion sampleMotion = orbMotion(animationTime[sample]);
        for (int i = 0; i < ORB_COUNT; i++) {
          OrbTrailPosition *point = &cached->positions[i];
          float depth;
          orbFormationPosition(formation, i, formationTime[sample], animationTime[sample], &sampleMotion,
                               centerX, centerY, radiusX, radiusY, &point->x, &point->y, &depth, &point->opacity);
        }
      }
      cachedSamples[sample] = cached;
      continue;
    }
    motion[sample] = orbMotion(animationTime[sample]);
  }
  for (int i = 0; i < ORB_COUNT; i++) {
    orbFormationPosition(formation, i, formationMs, animationTime[0], &motion[0],
                         centerX, centerY, radiusX, radiusY,
                         &positionsX[i], &positionsY[i],
                         &depths[i], &opacities[i]);
  }

  // (Cs - 0) * As + Cd: overlapping halos merge into a brighter light.
  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 2, 0, 1, 0), 0);
  // Existing tails show motion. These longer tails grow along each shape's
  // contours and retract during the transition to the next formation.
  const float fromExtent = 1.0f - blend;
  const float toExtent = blend;
  const int edgeAlpha = (int)(0x40 * (1.0f + selectionPulse * 0.25f));
  const int logoAlpha = (int)((formationMode == 2 ? 0x18 : 0x50) *
                              (1.0f + selectionPulse * 0.25f));
  drawOrbFormationEdges(formation->from, fromExtent,
                        centerX, centerY, radiusX, radiusY,
                        animationTime[0], &motion[0], trailZ,
                        (int)(edgeAlpha * fromExtent));
  drawOrbFormationEdges(formation->to, toExtent,
                        centerX, centerY, radiusX, radiusY,
                        animationTime[0], &motion[0], trailZ,
                        (int)(edgeAlpha * toExtent));
  if (formation->from == ORB_SHAPE_SPHERE)
    drawOrbSphereGuides(centerX, centerY, radiusX, radiusY,
                        animationTime[0], &motion[0], trailZ,
                        (int)(edgeAlpha * fromExtent), fromExtent);
  if (formation->to == ORB_SHAPE_SPHERE)
    drawOrbSphereGuides(centerX, centerY, radiusX, radiusY,
                        animationTime[0], &motion[0], trailZ,
                        (int)(edgeAlpha * toExtent), toExtent);
  const float logoScale = orbLogoScale(radiusX, &motion[0]);
  if (formation->from == ORB_SHAPE_LUNA)
    drawOrbLogoWordmark(centerX, centerY, logoScale, trailZ,
                        (int)(logoAlpha * fromExtent), fromExtent);
  if (formation->to == ORB_SHAPE_LUNA)
    drawOrbLogoWordmark(centerX, centerY, logoScale, trailZ,
                        (int)(logoAlpha * toExtent), toExtent);
  const float logoStrength =
      (formation->from == ORB_SHAPE_LUNA ? fromExtent : 0.0f) +
      (formation->to == ORB_SHAPE_LUNA ? toExtent : 0.0f);
  const float trailScale = (1.0f - logoStrength * 0.4f) *
                           (1.0f - playtimeWeight * 0.15f);
  // Regular samples have unit opacity and share a style across all twelve orbs.
  // Breakup ribbons use the same scratch space for their individually timed points.
  union {
    OrbTrailStyle style[ORB_PLAYTIME_TRAIL_SEGMENTS + 1];
    OrbTrailPoint ribbon[ORB_TRAIL_SAMPLE_CAPACITY];
  } trail;
  if (!anchoredTrail) {
    for (int sample = 0; sample <= trailSegments; sample++) {
      const int remaining = trailSegments - sample;
      trail.style[sample].outerWidth = (3 + remaining * 6 / trailSegments) * trailScale;
      trail.style[sample].innerWidth = (2 + remaining * 3 / trailSegments) * trailScale;
      trail.style[sample].outerColor = orbLightColor(0x40, 0x78, 0xC8,
          4 + remaining * 28 / trailSegments, ORBS_COLOR_PART_TAILS);
      trail.style[sample].innerColor = orbLightColor(0xA0, 0xD8, 0xFF,
          5 + remaining * 45 / trailSegments, ORBS_COLOR_PART_TAILS);
    }
  }
  for (int i = 0; i < ORB_COUNT; i++) {
    const float x = positionsX[i];
    const float y = positionsY[i];
    const float depth = depths[i];
    const float opacity = opacities[i];
    float newX = x;
    float newY = y;
    if (anchoredTrail)
      trail.ribbon[0] = (OrbTrailPoint){.x = x, .y = y, .opacity = opacity, .remaining = 1.0f};
    for (int segment = 1; segment <= trailSegments; segment++) {
      float oldX, oldY, oldDepth, oldOpacity;
      if (cachedSamples[segment]) {
        const OrbTrailPosition *point = &cachedSamples[segment]->positions[i];
        oldX = point->x;
        oldY = point->y;
        oldOpacity = point->opacity;
      } else {
        orbFormationPosition(formation, i, formationTime[segment], animationTime[segment],
                             &motion[segment], centerX, centerY, radiusX, radiusY,
                             &oldX, &oldY, &oldDepth, &oldOpacity);
      }
      if (anchoredTrail) {
        const float remaining = (trailHistoryMs - trailAges[segment]) / (float)trailHistoryMs;
        trail.ribbon[segment] = (OrbTrailPoint){.x = oldX, .y = oldY, .opacity = oldOpacity, .remaining = remaining};
        continue;
      }
      const OrbTrailStyle *older = &trail.style[segment];
      const OrbTrailStyle *newer = &trail.style[segment - 1];
      drawOrbTrailSegment(oldX, oldY, newX, newY,
                          older->outerWidth, newer->outerWidth, trailZ,
                          older->outerColor, newer->outerColor);
      drawOrbTrailSegment(oldX, oldY, newX, newY,
                          older->innerWidth, newer->innerWidth, trailZ,
                          older->innerColor, newer->innerColor);
      newX = oldX;
      newY = oldY;
    }
    if (anchoredTrail)
      drawOrbTrailRibbon(trail.ribbon, trailSegments, trailScale, trailZ,
                         outerTrailColor, innerTrailColor, trailProfileBound);
    if (opacity <= 0.0f)
      continue;
    const float logoOrbScale = 1.0f - logoStrength * 0.5f;
    const float sizePulse = 1.0f + (lunaAnimationBlink()?1.0f:0.0f)*
        orbWave(glassPhase(elapsedMs,
                           ORB_SIZE_PULSE_MS + (uint32_t)(i % 4) * 170U,
                           (uint32_t)i * 311U)) *
        (0.32f - playtimeWeight * 0.20f) / 127.0f;
    const float haloRadius = (18.0f + depth / 14.0f) * glowScale / 100.0f *
                             1.12f *
                             logoOrbScale * sizePulse *
                              (1.0f + selectionPulse * 0.22f) *
                              (1.0f + playtimeWeight * 0.10f);
    const float coreRadius = (5.6f + depth / 52.0f) * glowScale / 100.0f *
                             1.12f *
                             logoOrbScale * sizePulse *
                             (1.0f + selectionPulse * 0.12f);
    const int haloAlpha = (int)((0x13 + depth / 13.0f) * 1.20f * opacity *
                                 (1.0f + selectionPulse * 0.45f) *
                                 (1.0f - playtimeWeight * 0.08f));
    int coreAlpha = (int)((0x50 + depth / 3.0f) * 1.10f * opacity *
                           (1.0f + selectionPulse * 0.22f) *
                           (1.0f - playtimeWeight * 0.18f));
    if (coreAlpha > 0x80)
      coreAlpha = 0x80;

    if (ambientOrbsAppearance == ORBS_APPEARANCE_PS2_ORIGINAL &&
        originalMasksLoaded) {
      const float originalSize = 1.0f / (1.0f + depth / 640.0f);
      drawOriginalOrbSprite(x, y, originalSize, trailZ + 1,
                            0x30, 0x62, 0x80, opacity, 1);
    } else {
      drawOrbGlowDisc(x, y, haloRadius, trailZ + 1,
                      orbLightColor(0x70, 0xA8, 0xE8, haloAlpha,
                                    ORBS_COLOR_PART_ORBS),
                      orbLightColor(0x70, 0xA8, 0xE8, 0,
                                    ORBS_COLOR_PART_ORBS));
      drawOrbGlowDisc(x, y, coreRadius, trailZ + 1,
                      orbLightColor(0xE0, 0xF0, 0xFF, coreAlpha,
                                    ORBS_COLOR_PART_ORBS),
                      orbLightColor(0xE0, 0xF0, 0xFF, 0,
                                    ORBS_COLOR_PART_ORBS));
    }
  }
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
}


void setAmbientOrbsBackgroundStyle(int enabled) {
  ambientOrbsBackgroundStyle = enabled != 0;
}

int drawAmbientOrbsBackground(uint32_t now) {
  if (!ambientOrbsBackgroundStyle)
    return 0;
  const int width = gsGlobal->Width;
  const int height = gsGlobal->Height;
  const uint32_t elapsedMs = now - backgroundStartMs;
  const uint64_t black = GS_SETREG_RGBA(0x00, 0x00, 0x00, 0x80);
  gsKit_prim_quad_gouraud(gsGlobal, 0, 0, width, 0, 0, height,
                          width, height, 0, black, black, black, black);
  drawAmbientOrbs(width * 65 / 100, height * 52 / 100,
                  width * 20 / 100, height * 30 / 100,
                   elapsedMs, elapsedMs, elapsedMs, 1, 1, 100, 0, 0);
  return 1;
}

void drawAmbientOrbsOrbit(int centerX, int centerY, int radiusX,
                          int radiusY, uint32_t now, int trailZ) {
  const uint32_t elapsedMs = now - backgroundStartMs;
  drawAmbientOrbs(centerX, centerY, radiusX, radiusY, elapsedMs,
                   elapsedMs, elapsedMs, 1, 1, 100, trailZ, 1);
}

void drawAmbientOrbsSystemConfig(uint64_t clockMs, uint32_t now,
                                 uint32_t elapsedMs, int trailZ) {
  const uint32_t frame = (uint32_t)((uint64_t)elapsedMs * 60U / 1000U);
  const int16_t tiltTarget = (int16_t)((clockMs % 43200000U) * 65536U / 43200000U);
  const int16_t spinTarget = (int16_t)((clockMs % 60000U) * 65536U / 60000U);
  if (!systemConfigClockReady) {
    systemConfigRadius = 10.0f;
    systemConfigTilt = tiltTarget;
    systemConfigSpin = spinTarget;
    systemConfigFrame = frame;
    systemConfigClockReady = 1;
  }
  // UpdateOrbs / CarouselClock: minute-driven radius and signed angle easing.
  // Bound catch-up after another background has been displayed for a while.
  const uint32_t missed = frame - systemConfigFrame;
  const uint32_t steps = missed < 120U ? missed : 120U;
  const float radiusTarget = 10.0f + 7.25f *
                             (clockMs % 3600000U) / 3600000.0f;
  for (uint32_t i = 0; i < steps; i++) {
    systemConfigRadius += (radiusTarget - systemConfigRadius) * 0.005f;
    if (systemConfigSpin > -201 && systemConfigSpin < 201)
      systemConfigTilt = tiltTarget;
    else
      systemConfigTilt = (int16_t)(systemConfigTilt +
                                   (int16_t)(tiltTarget - systemConfigTilt) * 0.1f);
    systemConfigSpin = (int16_t)(systemConfigSpin +
                                 (int16_t)(spinTarget - systemConfigSpin) * 0.1f);
  }
  systemConfigFrame = frame;
  SystemConfigOrbScene scene;
  scene.elapsedMs = elapsedMs;
  scene.radius = systemConfigRadius;
  systemConfigOrbRotations(&scene, clockMs);
  const int oldBackgroundColors = orbBackgroundColorsActive;
  orbBackgroundColorsActive = 0;
  drawOriginalOrbs(0, 0, 0, 0, now, trailZ, 1, &scene);
  orbBackgroundColorsActive = oldBackgroundColors;
}

void drawAmbientOrbsSplash(int centerX, int centerY, int radiusX,
                           int radiusY, uint32_t formationElapsed, int trailZ) {
  const uint32_t elapsedMs = splashStartMs + formationElapsed;
  drawAmbientOrbs(centerX, centerY, radiusX, radiusY, elapsedMs,
                   elapsedMs, elapsedMs, 1, 1, 100, trailZ, 2);
}
