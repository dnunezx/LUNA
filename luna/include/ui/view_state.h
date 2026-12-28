#ifndef LUNA_UI_VIEW_STATE_H
#define LUNA_UI_VIEW_STATE_H

#include "target.h"
#include "ui/appearance.h"
#include "ui/navigation.h"
#include "ui/view_scroll.h"
#include "ui/ambient_orbs.h"
#include "ui/graphics.h"
#include "ui/views.h"

// Explicit startup preference on the metadata drive; never saved by navigation.
// Missing or invalid state falls back to List. Callers skip disabled views.
UILibraryView loadStartupLibraryView(Target *target);
int saveStartupLibraryView(Target *target, UILibraryView view);

// Game mode uses the same metadata drive; absent/invalid state defaults to All.
TargetFilter loadLastGameMode(Target *target);
int saveLastGameMode(Target *target, TargetFilter filter);

// List, Collections, Orbit, and 3D are enabled without a saved selection.
uint32_t loadEnabledLibraryViews(Target *target);

// Ambient sound defaults to on when no valid preference has been saved.
int loadAmbientSoundEnabled(Target *target);

#endif
