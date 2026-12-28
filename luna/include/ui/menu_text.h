#ifndef LUNA_MENU_TEXT_H
#define LUNA_MENU_TEXT_H
#include <stdint.h>

// Select the hub (0) or its page (1) before preparing, binding and drawing.
// Their atlases stay independent while both are visible in a transition.
enum { LUNA_MENU_TEXT_SLOTS=11 };
typedef struct { int y,w,h; } LunaMenuLine;
void uiMenuTextPage(int page);
const LunaMenuLine *uiMenuLine(int slot,const char *text,int heading,int limit);
int uiMenuTextBind(void);
void uiMenuLineDraw(const LunaMenuLine *line,float cx,float cy,uint64_t color);
void uiMenuTextClose(void);

// Native, single-line menu text in screen pixels. The width includes the
// fitted ink and advances. The shadow is clipped to the same [left,right) box.
enum { LUNA_INK_LABEL, LUNA_INK_DISABLED, LUNA_INK_HEADING };
int uiMenuInkWidth(const char *text,int maxWidth);
// Untruncated first-line bounds, including fallback glyphs and overhangs.
int uiMenuInkFullWidth(const char *text);
void uiMenuInkDraw(int left,int top,int right,int z,const char *text,
                   int rightAligned,int role,float opacity);
// Scroll left by the caller's pixel offset, clipping glyphs to both edges.
void uiMenuInkMarquee(int left,int top,int right,int z,const char *text,int scrollX,float opacity);
#endif
