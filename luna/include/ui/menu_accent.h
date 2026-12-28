#ifndef LUNA_UI_MENU_ACCENT_H
#define LUNA_UI_MENU_ACCENT_H

typedef enum {
  LUNA_ACCENT_CLASSIC, LUNA_ACCENT_VIOLET, LUNA_ACCENT_AMBER,
  LUNA_ACCENT_GREEN, LUNA_ACCENT_RED, LUNA_ACCENT_ORIGINAL, LUNA_ACCENT_COUNT
} LunaMenuAccent;

void uiMenuAccentSet(LunaMenuAccent accent);
LunaMenuAccent uiMenuAccent(void);
// Normalized RGB for selectable text, independent of the glass palette.
const float *uiMenuAccentRGB(int disabled);

#endif
