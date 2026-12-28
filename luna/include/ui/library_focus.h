#ifndef LUNA_LIBRARY_FOCUS_H
#define LUNA_LIBRARY_FOCUS_H

#include "ui/view_internal.h"
#include "ui/language.h"
#include "ui/menu_focus.h"
#include "ui/menu_text.h"

int uiLibraryFocusRepeating(void);
uint32_t uiLibraryFocusGeneration(void);

typedef struct {
  LunaMenuFocus plane;
  uint32_t lastFrame, generation;
} LibraryFocus;

// Camera projection is already applied by the GS drawing wrappers. Convert
// only from the library's screen pixels to the Nexus 640x480 design canvas.
static inline int libraryFocusDraw(LibraryFocus *focus, uint32_t frame, int selected,
                                   float cx, float cy, float width, float height,
                                   int z, float opacity, int follow) {
  if (width <= 0 || height <= 0 || opacity <= 0) return 1;
  float sx = 640.0f / gsGlobal->Width, sy = 480.0f / gsGlobal->Height;
  LunaMenuFocus *p = &focus->plane;
  // Returning to a view must discard its unfinished move, even for the same
  // title. Game Options keeps the generation and the current selector pulse.
  uint32_t generation = uiLibraryFocusGeneration();
  if (generation != focus->generation ||
      (selected != p->selected && frame - focus->lastFrame > 500))
    *p = (LunaMenuFocus){0};
  focus->generation = generation;
  focus->lastFrame = frame;
  if (follow) uiMenuFocusFollow(p, cx * sx, cy * sy);
  GSTEST test = *gsGlobal->Test;
  gsGlobal->Test->ATST = 6; // Transparent edges must not write depth.
  gsGlobal->Test->AREF = 0;
  gsGlobal->Test->AFAIL = 0;
  gsKit_set_test(gsGlobal, GS_ATEST_ON);
  int ready = uiMenuFocusDrawZ(p, selected, uiLibraryFocusRepeating(), cx * sx, cy * sy, width * sx,
                               height * sy, opacity, z);
  *gsGlobal->Test = test;
  gsKit_set_test(gsGlobal, test.ATE ? GS_ATEST_ON : GS_ATEST_OFF);
  return ready;
}

static inline void libraryTabs(LibraryFocus *focus, uint32_t frame, int favorites,
                               const char *label, int x, int y, int fx, int fy, int right) {
  const char *other = lunaText("Favorites");
  int left = favorites ? fx : x, top = favorites ? fy : y;
  int width = uiMenuInkWidth(favorites ? other : label, right - left);
  float line = getFontLineHeight();
  if (!libraryFocusDraw(focus,frame,favorites,left+width*.5f,top+line*.5f,width,line,4,1,0))
    drawPSBBNFocusGlow(left,top,right,left+width);
  uiMenuInkDraw(x,y,right,6,label,0,LUNA_INK_LABEL,favorites ? .75f : 1);
  uiMenuInkDraw(fx,fy,right,6,other,0,LUNA_INK_LABEL,favorites ? 1 : .75f);
}

static inline void libraryTitle(int left, int top, int right, int z,
                                const char *text, float opacity) {
  int width = uiMenuInkWidth(text, right - left);
  uiMenuInkDraw(left + (right - left - width) / 2,top,right,z,text,0,LUNA_INK_LABEL,opacity);
}

#endif
