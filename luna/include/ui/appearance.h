#ifndef LUNA_UI_APPEARANCE_H
#define LUNA_UI_APPEARANCE_H

#include "target.h"
#include "ui/animation.h"
#include "ui/menu_accent.h"
#include <stdint.h>

enum {
  LUNA_CUBE_COLOR_ORIGINAL, LUNA_CUBE_COLOR_CYAN, LUNA_CUBE_COLOR_BLUE,
  LUNA_CUBE_COLOR_VIOLET, LUNA_CUBE_COLOR_ROSE, LUNA_CUBE_COLOR_GREEN,
  LUNA_CUBE_COLOR_GOLD, LUNA_CUBE_COLOR_COUNT
};
enum { LUNA_CUBE_FINISH_CLEAR, LUNA_CUBE_FINISH_FROSTED, LUNA_CUBE_FINISH_COUNT };
enum { LUNA_CUBE_GLOW_ORIGINAL, LUNA_CUBE_GLOW_SOFT, LUNA_CUBE_GLOW_OFF, LUNA_CUBE_GLOW_COUNT };
enum {
  LUNA_CUBE_MOTION_ORIGINAL, LUNA_CUBE_MOTION_NEXUS, LUNA_CUBE_MOTION_LUNAR_ORBIT,
  LUNA_CUBE_MOTION_WAVE, LUNA_CUBE_MOTION_MAGNETIC, LUNA_CUBE_MOTION_COUNT
};

typedef struct LunaMenuCubes {
  uint32_t color, finish, glow, motion;
} LunaMenuCubes;

enum {
  LUNA_THEME_UNSET, LUNA_THEME_LUNA, LUNA_THEME_UNDERGROUND, LUNA_THEME_STATIC_X,
  LUNA_THEME_PHANTOM, LUNA_THEME_ECLIPSE, LUNA_THEME_INFERNO, LUNA_THEME_GLACIER,
  LUNA_THEME_MATRIX, LUNA_THEME_SAKURA, LUNA_THEME_THUNDER, LUNA_THEME_NEBULA,
  LUNA_THEME_SOLAR, LUNA_THEME_BLOOD_MOON, LUNA_THEME_MIDNIGHT, LUNA_THEME_COUNT
};
extern const char *const lunaThemeNames[LUNA_THEME_COUNT];

// Storage values have explicit names; enum ordinals are never serialized.
typedef struct {
  uint32_t background, glassColor, font, ambientSound, enabledViews;
  uint32_t classicOverlap, collectionGameList, ps1CaseStyle;
  uint32_t orbsTheme, orbsAppearance, orbsColor, tailsColor, orbShapes;
  uint32_t ringColor;
  uint32_t spaceSpeed, spaceDepth;
  uint32_t ringEffectsColor;
  uint32_t ringOrbInteriorColor;
  uint32_t neoSpeed, neoDensity, neoColor;
  uint32_t collectionCoverEcho;
  LunaAnimations animations;
  LunaMenuCubes menuCubes;
  uint32_t themeBase; // Reset target only. Never overwrite individual settings at load.
  uint32_t menuAccent;
  uint32_t collectionPs1Frame;
} LunaAppearance;

// Always fills settings, including legacy/default fallback on read errors.
int loadAppearance(Target *target, LunaAppearance *settings);
int saveAppearance(Target *target, const LunaAppearance *settings);
// Device maps and mounted metadata locations can change during a rescan.
void resetAppearanceCache(void);
// Internal migration reader: preserves the individual files' existing rules.
void loadLegacyAppearance(Target *target, LunaAppearance *settings);

#endif
