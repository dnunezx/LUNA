#ifndef LUNA_CUBE_MENU_H
#define LUNA_CUBE_MENU_H
#include <stdint.h>
#include "ui/menu_focus.h"

struct LunaMenuCubes;
void uiCubeMenuSetAppearance(const struct LunaMenuCubes *style);
// Show a live formation for Motion and paired material samples otherwise.
void uiCubeAppearancePreviewDraw(float opacity,int motion);

enum { LUNA_MENU_VISIBLE_ROWS = 7 };
enum { LUNA_MENU_PANEL_ROWS = 8 };
static inline int uiMenuPanelRows(int capacity) {
  if(capacity<1)return 1;
  return capacity<LUNA_MENU_PANEL_ROWS?capacity:LUNA_MENU_PANEL_ROWS;
}
int uiMenuFirstRow(int first,int visible,int selected,int count);
int uiCubeMenuRepeating(void);
int uiMenuRepeatInput(int held,int input,int *frames,int fps);
void uiMenuPageTitle(const char *section,const char *title,float opacity);

// A list and an overlaid picker can both be visible. Only their textures are shared.
typedef struct {
  int active,leaving;
  uint32_t entered,changed,exitStart;
  float fromY,fromH,targetY,targetH,y,h,exitAlpha;
} LunaScrollbar;
// Right-side list gutter in screen pixels. The glow extends inward.
void uiListScrollbarDraw(LunaScrollbar *bar,int left,int top,int bottom,
                         int total,int first,int visible,int z,float opacity);

// Native-size menu text, fitted at UTF-8 boundaries with an ellipsis when needed.
void uiCubeMenuTextDraw(int left, int top, int right, int z, uint64_t color,
                        const char *text, int rightAligned);
// Shared description area below the pane, with room for two native-size lines.
void uiCubeMenuHelpDraw(int left,int right,uint64_t color,const char *text);
struct PromptBar;
void uiCubeSubmenuFooterDraw(const struct PromptBar *bar,float opacity);
enum { LUNA_CUBE_BACK, LUNA_CUBE_VMC, LUNA_CUBE_STORAGE,
       LUNA_CUBE_EXIT, LUNA_CUBE_SHUTDOWN, LUNA_CUBE_DEFAULTS,
       LUNA_CUBE_DISPLAY, LUNA_CUBE_IGR_RETURN, LUNA_CUBE_ABOUT };
typedef struct {
  const char *title;
  int count; // -1 leaves the list area free for custom controls.
  const char *(*label)(void *context, int row);
  const char *(*value)(void *context, int row);
  const char *(*description)(void *context, int row);
  void (*adjust)(void *context, int row, int direction);
  void *context;
  const char *status;
  const char *sectionTitle;
  const char *subtitle;
  int libraryFooter;
  int stackedValues;
  // Optional tab labels; the caller owns which tab is accessible.
  const char *const *tabs;
  int tabCount, selectedTab;
  int listBottom; // Optional row-area limit in 480-line layout coordinates.
  int listRight; // Optional space for a preview beside the controls.
  int menuAccents; // Interface controls with a live font and color preview.
  int browserLayout; // Preserve literal filenames and details supplied by the browser.
  int (*disabled)(void *context,int row);
  int *firstRow; // Optional scroll position owned by this section.
} LunaCubePage;
enum { LUNA_CUBE_SUBMENU_STAY, LUNA_CUBE_SUBMENU_BACK, LUNA_CUBE_SUBMENU_DONE };
struct LunaCubeHub;
typedef struct {
  void *context;
  void (*begin)(void *context);
  void (*draw)(void *context, float opacity);
  int (*input)(void *context, int buttons);
  void (*end)(void *context);
  int paneWidth;  // Design units at 640 wide. Zero uses the standard 500.
  // Use a second cube list in place of a panel. Refresh after input and return its selection.
  int (*list)(void *context, struct LunaCubeHub *hub);
} LunaCubeSubmenu;
typedef struct LunaCubeHub {
  const char *title;
  const char *const *labels;
  int count;
  const LunaCubeSubmenu *submenus;
  int submenuCount;
  int confirmRow; // -1 when no category needs a confirmation press.
  const char *confirmText;
  void *context;
  const char *(*description)(void *context, int row);
  const char *subtitle;
  int libraryFooter;
  // Optional live scene. Return nonzero once the closing scene is restored.
  int (*background)(void *context, int closing);
  int (*input)(void *context, int buttons);
  void (*footer)(void *context, float pageProgress);
  enum { CUBE_LOGO_DEFAULT, CUBE_LOGO_SETTINGS, CUBE_LOGO_SETTINGS_THEMED, CUBE_LOGO_CLASSIC } logo;
  // Standalone lists also support shoulder-button page jumps.
  int scrollable;
  int settingsLayout; // Nexus System Configuration column, up to eight visible rows.
  int literalLabels;
  int *firstRow; // Optional window to restore on return to a standalone list.
  int (*drawSubtitle)(void *context, float left, float top, float right, float bottom, float opacity);
} LunaCubeHub;
// The scene also accommodates one partially visible row while scrolling.
int uiCubeHubLoop(int *selected, const char *status, const LunaCubeHub *hub);
// Redraw the active hub or page beneath a blocking picker, without presenting.
void uiCubeHubDrawBackdrop(void);
// CubeGlass panel in screen pixels; borrows scratch pages after the live scene.
// Nested sheets borrow the active hub's materials; Close releases standalone panels only.
void uiCubePanelGlassDraw(int left, int top, int right, int bottom, int z, int fillAlpha);
void uiCubePanelGlassClose(void);
int uiCubeQuickMenuGlassDraw(int left, int top, int right, int bottom);
void uiCubeQuickMenuGlassClose(void);
// Game Options uses the library footer's margins, height, and prompt spacing.
void uiCubeOptionsFooterDraw(const char *action, float opacity);
void uiCubeOptionsFooterTransitionDraw(float libraryProgress, float pageProgress);

/* Shared crystal scene adapter for the genre browser and About LUNA. */
typedef struct { float x,y,z,rx,ry,rz,alpha,highlight,r,g,b,rff0,rff1; } LunaGenreCrystal;
void uiCubeGenreBegin(void);
void uiCubeGenreDraw(const LunaGenreCrystal *crystals,int count,float sceneScale);
void uiCubeGenreEnd(void);
typedef struct {
  int selected,first;
  LunaMenuFocus menuFocus;
  LunaScrollbar scrollbar;
  int repeated; // Input from a standalone page outside the hub controller.
} LunaCubePageFocus;
// Replace the active page's contents while retaining its expanded crystal.
void uiCubeHubPageDraw(const LunaCubePage *page, int selected,
                       LunaCubePageFocus *focus);
// Draw page contents into the shared settings scene without presenting a frame.
void uiCubeSubmenuPageDraw(const LunaCubePage *page, int selected,
                         LunaCubePageFocus *focus, float opacity);
void uiCubeSubmenuFocusDraw(int left, int top, int right, int bottom, float opacity);
enum { LUNA_SETTINGS_SUBMENU_COUNT = 5 };
int uiCubeSettingsLoop(int *selected, const char *status,
                       const LunaCubeSubmenu submenus[LUNA_SETTINGS_SUBMENU_COUNT]);
#endif
