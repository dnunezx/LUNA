#ifndef LUNA_QUICK_PLAY_H
#define LUNA_QUICK_PLAY_H

#include "target.h"
#include "rocket_quick_play.h"

void quickPlayConfigure(const char *directory);
int quickPlayExport(Target *target);
int quickPlayReadSelection(RocketQuickPlay *header);
Target *quickPlayFindTarget(TargetList *titles, const RocketQuickPlay *header);

#endif
