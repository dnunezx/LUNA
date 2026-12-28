#ifndef LUNA_MENU_FOCUS_H
#define LUNA_MENU_FOCUS_H
#include <stdint.h>

typedef struct { float x,y,w,h,alpha; } LunaMenuFocusPlane;

// Each list owns its animation. Zero-initialize to show the first target
// settled. Only changes to the selection trigger a move.
typedef struct {
  LunaMenuFocusPlane from,current;
  float dx,dy,tangentX,tangentY;
  uint32_t start,duration;
  int active,selected;
} LunaMenuFocus;

// Anchor the glow to already-animated artwork or a sliding overlay. Only
// the size and pulse animate independently of the existing position clock.
static inline void uiMenuFocusFollow(LunaMenuFocus *p,float cx,float cy) {
  p->current.x=p->from.x=cx;
  p->current.y=p->from.y=cy;
  p->dx=p->dy=p->tangentX=p->tangentY=0;
}

// Pass the fitted label's center and size on the 640x480 canvas. The caller
// supplies the scissor and rebinds its text after the indexed focus texture.
// A zero result indicates an unavailable texture.
int uiMenuFocusDraw(LunaMenuFocus *state,int selected,int repeated,
                    float centerX,float centerY,float width,float height,float opacity);
// Library artwork uses different depth layers in each view.
int uiMenuFocusDrawZ(LunaMenuFocus *state,int selected,int repeated,
                     float centerX,float centerY,float width,float height,float opacity,int z);
// For projected artwork the caller supplies the full, padded plane and move time.
int uiMenuFocusPlaneDraw(LunaMenuFocus *state,int selected,uint32_t moveMs,
                        float centerX,float centerY,float width,float height,float opacity,int z);
// Release the shared texture after pending graphics transfers have drained.
void uiMenuFocusClose(void);
// Unlike the design-space plane, this helper takes the fitted on-screen bounds.
void uiMenuRowFocus(LunaMenuFocus *focus,int selected,int left,int top,
                    int width,int height,float opacity);

void uiMenuRowFocusRepeat(LunaMenuFocus *focus,int selected,int repeated,int left,int top,
                          int width,int height,float opacity);

#endif
