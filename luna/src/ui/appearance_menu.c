/* Standalone launcher appearance editor; game-specific options live elsewhere. */
#include "ui/appearance_menu.h"
#include "ui/appearance.h"
#include "ui/ring_menu.h"
#include "ui/cube_menu.h"
#include "ui/view_internal.h"
#include "ui/view_state.h"
#include "ui/language.h"
#include "ui/pad.h"
#include "ui/navigation.h"
#include "ui/ambient.h"
#include "ui/space_flight.h"
#include "ui/neo.h"
#include "ui/nexus_atmosphere.h"
#include "ui/file_manager.h"
#include "options.h"
#include "storage.h"
#include <libpad.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { AP_THEMES,AP_BACKGROUND,AP_INTERFACE,AP_CUBES,AP_START,AP_VIEWS,AP_MOTION,AP_CATEGORY_COUNT };
enum { AP_GLASS,AP_FONT,AP_ACCENT,AP_INTERFACE_COUNT };
enum {
  AP_VIEW_LAYOUT = 1 + UI_VIEW_COUNT, AP_VIEW_PS1_CASE, AP_VIEW_PS1_FRAME,
  AP_VIEW_GAME_LIST, AP_VIEW_COVER_ECHO, AP_VIEW_ROW_COUNT
};
enum { AP_RING,AP_EXTERIOR,AP_INTERIOR,AP_RING_RESET,AP_RING_COUNT };
enum { AP_CUBE_COLOR,AP_CUBE_FINISH,AP_CUBE_GLOW,AP_CUBE_MOTION,AP_CUBE_RESET,AP_CUBE_ROW_COUNT };
static const char *const categories[AP_CATEGORY_COUNT]={
  "Themes","Backgrounds","Interface","Menu Cubes","Start Menu","Library Views","Motion & Sound"
};
static const char *const backgrounds[]={"Stars & Cubes","Ambient Orbs","Red Clouds",
  "System Configuration","Neo","Aurora","Ronin","Torch","Tempest","Space Flight","Underground","Static-X","Phantom","PSBBN-Nexus"};
_Static_assert(sizeof(backgrounds)/sizeof(*backgrounds)==LIBRARY_BACKGROUND_COUNT,"Update background labels");
typedef struct {
  LibraryBackground background;
  GlassColorPreset glass;
  LunaRingColor ring,exterior,interior;
  LunaMenuCubes cubes;
  NeoColor rain;
  AmbientOrbsColor orbs;
} AppearanceTheme;
static const AppearanceTheme appearanceThemes[LUNA_THEME_COUNT] = {
  [LUNA_THEME_LUNA]={LIBRARY_BACKGROUND_STARS, GLASS_COLOR_ORIGINAL,
    LUNA_RING_ORIGINAL,LUNA_RING_ORIGINAL,LUNA_RING_ORIGINAL,
    .cubes={LUNA_CUBE_COLOR_ORIGINAL,LUNA_CUBE_FINISH_CLEAR,LUNA_CUBE_GLOW_ORIGINAL}},
  [LUNA_THEME_UNDERGROUND]={LIBRARY_BACKGROUND_UNDERGROUND, GLASS_COLOR_UNDERGROUND,
    LUNA_RING_CRIMSON,LUNA_RING_CRIMSON,LUNA_RING_INTERIOR_DARK,
    .cubes={LUNA_CUBE_COLOR_ROSE,LUNA_CUBE_FINISH_CLEAR,LUNA_CUBE_GLOW_SOFT}},
  [LUNA_THEME_STATIC_X]={LIBRARY_BACKGROUND_STATIC_X, GLASS_COLOR_STATIC_X,
    LUNA_RING_BLUE,LUNA_RING_BLUE,LUNA_RING_INTERIOR_DARK,
    .cubes={LUNA_CUBE_COLOR_BLUE,LUNA_CUBE_FINISH_CLEAR,LUNA_CUBE_GLOW_ORIGINAL}},
  [LUNA_THEME_PHANTOM]={LIBRARY_BACKGROUND_PHANTOM, GLASS_COLOR_PHANTOM,
    LUNA_RING_WHITE,LUNA_RING_WHITE,LUNA_RING_INTERIOR_DARK,
    .cubes={LUNA_CUBE_COLOR_ORIGINAL,LUNA_CUBE_FINISH_FROSTED,LUNA_CUBE_GLOW_SOFT}},
  [LUNA_THEME_ECLIPSE]={LIBRARY_BACKGROUND_SPACE_FLIGHT, GLASS_COLOR_BLACK,
    LUNA_RING_VIOLET,LUNA_RING_WHITE,LUNA_RING_WHITE,
    .cubes={LUNA_CUBE_COLOR_VIOLET,LUNA_CUBE_FINISH_CLEAR,LUNA_CUBE_GLOW_SOFT}},
  [LUNA_THEME_INFERNO]={LIBRARY_BACKGROUND_TORCH, GLASS_COLOR_UNDERGROUND,
    LUNA_RING_CRIMSON,LUNA_RING_CRIMSON,LUNA_RING_INTERIOR_DARK,
    .cubes={LUNA_CUBE_COLOR_GOLD,LUNA_CUBE_FINISH_CLEAR,LUNA_CUBE_GLOW_ORIGINAL}},
  [LUNA_THEME_GLACIER]={LIBRARY_BACKGROUND_ORBS, GLASS_COLOR_WHITE_GRAY,
    LUNA_RING_CYAN,LUNA_RING_WHITE,LUNA_RING_WHITE,
    .cubes={LUNA_CUBE_COLOR_CYAN,LUNA_CUBE_FINISH_FROSTED,LUNA_CUBE_GLOW_SOFT},
    .orbs=ORBS_COLOR_CYAN},
  [LUNA_THEME_MATRIX]={LIBRARY_BACKGROUND_NEO, GLASS_COLOR_CYBER,
    LUNA_RING_GREEN,LUNA_RING_GREEN,LUNA_RING_INTERIOR_DARK,
    .cubes={LUNA_CUBE_COLOR_GREEN,LUNA_CUBE_FINISH_CLEAR,LUNA_CUBE_GLOW_ORIGINAL},
    .rain=NEO_COLOR_GREEN},
  [LUNA_THEME_SAKURA]={LIBRARY_BACKGROUND_RONIN, GLASS_COLOR_BLACK,
    LUNA_RING_ROSE,LUNA_RING_VIOLET,LUNA_RING_WHITE,
    .cubes={LUNA_CUBE_COLOR_ROSE,LUNA_CUBE_FINISH_CLEAR,LUNA_CUBE_GLOW_SOFT}},
  [LUNA_THEME_THUNDER]={LIBRARY_BACKGROUND_TEMPEST, GLASS_COLOR_STATIC_X,
    LUNA_RING_BLUE,LUNA_RING_WHITE,LUNA_RING_WHITE,
    .cubes={LUNA_CUBE_COLOR_BLUE,LUNA_CUBE_FINISH_FROSTED,LUNA_CUBE_GLOW_ORIGINAL}},
  [LUNA_THEME_NEBULA]={LIBRARY_BACKGROUND_AURORA, GLASS_COLOR_ORIGINAL,
    LUNA_RING_VIOLET,LUNA_RING_GREEN,LUNA_RING_WHITE,
    .cubes={LUNA_CUBE_COLOR_CYAN,LUNA_CUBE_FINISH_CLEAR,LUNA_CUBE_GLOW_ORIGINAL}},
  [LUNA_THEME_SOLAR]={LIBRARY_BACKGROUND_ORBS, GLASS_COLOR_BLACK,
    LUNA_RING_WHITE,LUNA_RING_WHITE,LUNA_RING_WHITE,
    .cubes={LUNA_CUBE_COLOR_GOLD,LUNA_CUBE_FINISH_CLEAR,LUNA_CUBE_GLOW_SOFT},
    .orbs=ORBS_COLOR_GOLD},
  [LUNA_THEME_BLOOD_MOON]={LIBRARY_BACKGROUND_RED_CLOUDS, GLASS_COLOR_UNDERGROUND,
    LUNA_RING_CRIMSON,LUNA_RING_CRIMSON,LUNA_RING_INTERIOR_DARK,
    .cubes={LUNA_CUBE_COLOR_ROSE,LUNA_CUBE_FINISH_CLEAR,LUNA_CUBE_GLOW_SOFT}},
  [LUNA_THEME_MIDNIGHT]={LIBRARY_BACKGROUND_NEO, GLASS_COLOR_BLACK,
    LUNA_RING_BLUE,LUNA_RING_CYAN,LUNA_RING_INTERIOR_DARK,
    .cubes={LUNA_CUBE_COLOR_BLUE,LUNA_CUBE_FINISH_CLEAR,LUNA_CUBE_GLOW_SOFT},
    .rain=NEO_COLOR_BLUE}
};
// Apply a palette once. The individual controls remain the source of truth.
static void appearanceApplyTheme(LunaAppearance *a,int theme) {
  const AppearanceTheme *t=&appearanceThemes[theme];
  a->background=t->background;
  a->glassColor=t->glass;
  a->ringColor=t->ring;
  a->ringEffectsColor=t->exterior;
  a->ringOrbInteriorColor=t->interior;
  a->menuCubes.color=t->cubes.color;
  a->menuCubes.finish=t->cubes.finish;
  a->menuCubes.glow=t->cubes.glow;
  if(t->background==LIBRARY_BACKGROUND_NEO)a->neoColor=t->rain;
  if(t->background==LIBRARY_BACKGROUND_ORBS) {
    // The PS2 Original artwork ignores custom colors. Keep its motion settings.
    a->orbsAppearance=ORBS_APPEARANCE_LUNA;
    a->orbsColor=a->tailsColor=t->orbs;
  }
}

// Compare only settings the preset owns. Other wallpapers may retain their
// own custom colors, speeds and shapes without changing the displayed name.
static int appearanceMatchesTheme(const LunaAppearance *a,int theme) {
  LunaAppearance expected=*a;
  appearanceApplyTheme(&expected,theme);
  return !memcmp(&expected,a,sizeof(expected));
}
static int appearanceResetThemeIndex(const LunaAppearance *a) {
  if(a->themeBase>LUNA_THEME_UNSET && a->themeBase<LUNA_THEME_COUNT)return a->themeBase;
  // Older saves have no reset target. Prefer an exact match, then retain
  // the original four themes' fallback for customized palettes.
  for(int i=LUNA_THEME_LUNA;i<LUNA_THEME_COUNT;i++)
    if(a->background==appearanceThemes[i].background && appearanceMatchesTheme(a,i))return i;
  for(int i=LUNA_THEME_UNDERGROUND;i<=LUNA_THEME_PHANTOM;i++)
    if(a->glassColor==appearanceThemes[i].glass)return i;
  for(int i=LUNA_THEME_UNDERGROUND;i<=LUNA_THEME_PHANTOM;i++)
    if(a->background==appearanceThemes[i].background)return i;
  return LUNA_THEME_LUNA;
}
static const char *const colors[]={"Original","Cyan","Violet","Rose","Green","Gold","White"};
static const char *const menuAccentLabels[]={
  "Classic Blue","Midnight Violet","Amber","Green","Red","Original"
};
_Static_assert(sizeof(menuAccentLabels)/sizeof(*menuAccentLabels)==LUNA_ACCENT_COUNT,"Update menu accent labels");
static const char *const menuCubeColors[LUNA_CUBE_COLOR_COUNT]={
  "Original","Cyan","Blue","Violet","Rose","Green","Gold"
};
static const char *const menuCubeFinishes[LUNA_CUBE_FINISH_COUNT]={"Clear","Frosted"};
static const char *const menuCubeGlows[LUNA_CUBE_GLOW_COUNT]={"Original","Soft","Off"};
static const char *const menuCubeMotions[]={
  "Original","psbbn-Nexus","Lunar Orbit","Wave","Magnetic"
};
_Static_assert(sizeof(menuCubeMotions)/sizeof(*menuCubeMotions)==LUNA_CUBE_MOTION_COUNT,"Update cube labels");
static const char *const shapes[]={
  "Diamond","Cube","Octahedron","Sphere","LUNA","Skull","Atom","Iron Cross",
  "Spiral Galaxy","Ripple"
};
_Static_assert(sizeof(shapes)/sizeof(*shapes)==ORB_SHAPE_PLAYTIME,"Update orb shape labels");
typedef struct {
  Target *target;
  LunaAppearance saved,pending,runtime;
  int category,loadError,theme;
  uint32_t savedAt;
  const char *message;
  char value[96];
  int rows[AP_CATEGORY_COUNT];
  int firstRows[AP_CATEGORY_COUNT],animationFirst[2];
  int animationEditor,animationRows[2];
  UILibraryView startupView;
  LunaCubePageFocus pageFocus;
} AppearanceEditor;

static void appearanceReleaseButtons(void) {
  while(pollInput()&(PAD_CROSS|PAD_CIRCLE|PAD_TRIANGLE|PAD_START))usleep(1000);
}
static int appearancePreview(AppearanceEditor *s,const LunaAppearance *a) {
  const LunaAppearance *old=&s->runtime;
  if(a->background!=old->background&&setLibraryBackground((LibraryBackground)a->background)) {
    setLibraryBackground((LibraryBackground)old->background);return -1;
  }
  if(a->font!=old->font&&setUIFont((UIFont)a->font)) {
    setLibraryBackground((LibraryBackground)old->background);return -1;
  }
  if(a->orbsAppearance!=old->orbsAppearance&&setAmbientOrbsAppearance((AmbientOrbsAppearance)a->orbsAppearance)) {
    setLibraryBackground((LibraryBackground)old->background);setUIFont((UIFont)old->font);return -1;
  }
  setGlassColorPreset((GlassColorPreset)a->glassColor);
  uiMenuAccentSet((LunaMenuAccent)a->menuAccent);
  uiCubeMenuSetAppearance(&a->menuCubes);
  uiRingSetColor((LunaRingColor)a->ringColor);
  uiRingSetEffectsColor((LunaRingColor)a->ringEffectsColor);
  uiRingSetOrbInteriorColor((LunaRingColor)a->ringOrbInteriorColor);
  setClassicArtOverlap(a->classicOverlap);setPs1CaseStyle((Ps1CaseStyle)a->ps1CaseStyle);
  setCollectionGameList(a->collectionGameList);ambientSetEnabled(a->ambientSound);
  setCollectionCoverEcho(a->collectionCoverEcho);
  setCollectionPs1Frame(a->collectionPs1Frame);
  lunaAnimationApply(&a->animations,uiNowMs());
  if(a->orbsTheme!=old->orbsTheme)setAmbientOrbsTheme((AmbientOrbsTheme)a->orbsTheme,uiNowMs());
  if(a->orbShapes!=old->orbShapes)setAmbientOrbsShapes(a->orbShapes,uiNowMs());
  setAmbientOrbsColor(ORBS_COLOR_PART_ORBS,(AmbientOrbsColor)a->orbsColor);
  setAmbientOrbsColor(ORBS_COLOR_PART_TAILS,(AmbientOrbsColor)a->tailsColor);
  lunaSpaceSetSpeed(a->spaceSpeed);lunaSpaceSetDepth(a->spaceDepth);
  setNeoAppearance(a->neoSpeed,a->neoDensity,a->neoColor);
  s->runtime=*a;return 0;
}
#include "appearance_animations.inc"
static UILibraryView enabledStartupView(UILibraryView view,uint32_t enabled) {
  return (enabled&(1U<<view))?view:lunaNavNextView(view,enabled);
}
static UILibraryView cycleStartupView(UILibraryView view,uint32_t enabled,int direction) {
  int index=0;
  while(index<UI_VIEW_COUNT&&lunaViewCycleOrder[index]!=view)index++;
  for(int step=1;step<=UI_VIEW_COUNT;step++) {
    UILibraryView candidate=lunaViewCycleOrder[(index+UI_VIEW_COUNT+direction*step)%UI_VIEW_COUNT];
    if(enabled&(1U<<candidate))return candidate;
  }
  return view;
}
static const char *appearanceHubDescription(void *context,int row) {
  AppearanceEditor *s=context;
  (void)row;
  // Keep the hub layout and allow errors to appear without category help.
  return s->message?s->message:"";
}
static int appearanceRowCount(AppearanceEditor *s) {
  if(s->category==AP_MOTION)return s->animationEditor?AP_ANIM_ROWS:AP_MOTION_COUNT;
  if(s->category==AP_THEMES)return 2;
  if(s->category==AP_VIEWS)return AP_VIEW_ROW_COUNT;
  if(s->category==AP_INTERFACE)return AP_INTERFACE_COUNT;
  if(s->category==AP_CUBES)return AP_CUBE_ROW_COUNT;
  if(s->category==AP_START)return AP_RING_COUNT;
  if(s->pending.background==LIBRARY_BACKGROUND_NEO)return 1+3;
  if(s->pending.background==LIBRARY_BACKGROUND_SPACE_FLIGHT)return 1+2;
  if(s->pending.background==LIBRARY_BACKGROUND_ORBS)return 1+4+ORB_SHAPE_PLAYTIME;
  return 1;
}
static const char *appearanceRowLabel(void *context,int row) {
  AppearanceEditor *s=context;
  switch(s->category) {
    case AP_MOTION:return appearanceAnimationLabel(s,row);
    case AP_THEMES:return row?"Reset theme":"Theme";
    case AP_INTERFACE:return (const char *const[]){"Glass style","Font","Menu Accents"}[row];
    case AP_CUBES:return (const char *const[]){"Color","Finish","Glow","Motion","Reset Menu Cubes"}[row];
    case AP_START:return (const char *const[]){"Ring color","Exterior glow","Interior glow","Reset colors"}[row];
    case AP_VIEWS:
      if(!row)return "Startup view";
      if(row<AP_VIEW_LAYOUT)return lunaNavViewLabel(lunaViewCycleOrder[row-1]);
      return (const char *const[]){"Cover and disc layout","PS1 case style","PS1 game frame",
                                 "Collections game list","Collections cover echo"}[row-AP_VIEW_LAYOUT];
    case AP_BACKGROUND:
      if(!row)return "Background";
      row--;
      if(s->pending.background==LIBRARY_BACKGROUND_NEO)return (const char *const[]){"Speed","Density","Color"}[row];
      if(s->pending.background==LIBRARY_BACKGROUND_SPACE_FLIGHT)return row?"Depth":"Speed";
      if(row<4)return (const char *const[]){"Behavior","Appearance","Orb color","Tail color"}[row];
      return shapes[row-4];
  }
  return NULL;
}
static const char *appearanceRowValue(void *context,int row) {
  AppearanceEditor *s=context;LunaAppearance *a=&s->pending;int value=0;
  switch(s->category) {
    case AP_MOTION:return appearanceAnimationValue(s,row);
    case AP_THEMES: {
      return (row || appearanceMatchesTheme(a,s->theme)) ? lunaThemeNames[s->theme] : "Custom";
    }
    case AP_INTERFACE:
      if(row==AP_FONT)return a->font==UI_FONT_PSBBN?"psbbn-Nexus":"DejaVu";
      if(row==AP_ACCENT)return menuAccentLabels[a->menuAccent];
      return (const char *const[]){"Original","Luminous","Cosmic","Cyber","Underground","Static-X","Phantom"}[a->glassColor];
    case AP_CUBES:
      if(row==AP_CUBE_COLOR)return menuCubeColors[a->menuCubes.color];
      if(row==AP_CUBE_FINISH)return menuCubeFinishes[a->menuCubes.finish];
      if(row==AP_CUBE_GLOW)return menuCubeGlows[a->menuCubes.glow];
      if(row==AP_CUBE_MOTION)return menuCubeMotions[a->menuCubes.motion];
      return NULL;
    case AP_START:
      if(row==AP_RING_RESET)return NULL;
      return (const char *const[]){"Original","Cyan","Blue","Violet","Rose","Green","White","Crimson","Dark"}[
        row==AP_RING?a->ringColor:row==AP_EXTERIOR?a->ringEffectsColor:a->ringOrbInteriorColor];
    case AP_VIEWS:
      if(!row)return lunaNavViewLabel(enabledStartupView(s->startupView,a->enabledViews));
      if(row<AP_VIEW_LAYOUT)value=(a->enabledViews>>lunaViewCycleOrder[row-1])&1;
      else if(row==AP_VIEW_LAYOUT)return a->classicOverlap?"Overlap":"Separate";
      else if(row==AP_VIEW_PS1_CASE)return a->ps1CaseStyle==PS1_CASE_SQUARE?"Square":"Tall";
      else if(row==AP_VIEW_PS1_FRAME)value=a->collectionPs1Frame;
      else if(row==AP_VIEW_GAME_LIST)value=a->collectionGameList;
      else value=a->collectionCoverEcho;
      break;
    case AP_BACKGROUND:
      if(!row)return backgrounds[a->background];
      row--;
      if(a->background==LIBRARY_BACKGROUND_NEO) {
        if(row==0)return (const char *const[]){"Slow","Normal","Fast"}[a->neoSpeed];
        if(row==1)return (const char *const[]){"Sparse","Normal","Dense"}[a->neoDensity];
        return (const char *const[]){"Green","Cyan","Blue","Violet","Red","Amber","White"}[a->neoColor];
      }
      if(a->background==LIBRARY_BACKGROUND_SPACE_FLIGHT) {
        snprintf(s->value,sizeof(s->value),"%u",(unsigned)(row?a->spaceDepth:a->spaceSpeed));return s->value;
      }
      if(a->background!=LIBRARY_BACKGROUND_ORBS)return "Ambient Orbs required";
      if(row==0)return a->orbsTheme==ORBS_THEME_LUNA?"LUNA":"PS2 Original";
      if(row==1)return a->orbsAppearance==ORBS_APPEARANCE_LUNA?"LUNA":"PS2 Original";
      if(row<4)return a->orbsAppearance==ORBS_APPEARANCE_PS2_ORIGINAL?"Original colors":colors[row==2?a->orbsColor:a->tailsColor];
      if(a->orbsTheme!=ORBS_THEME_LUNA)return "LUNA behavior required";
      value=(a->orbShapes>>(row-4))&1;
  }
  return value?"On":"Off";
}
static const char *appearanceRowDescription(void *context,int row) {
  AppearanceEditor *s=context;
  if(s->message)return s->message;
  if(s->category==AP_MOTION)return appearanceAnimationDescription(s,row);
  if(s->category==AP_VIEWS&&!row)return "Choose the enabled library view LUNA opens at startup.";
  if(s->category==AP_VIEWS&&row==AP_VIEW_PS1_FRAME)
    return "Show Nexus jewel cases on PS1 covers in Collections and Collections V2.";
  if(s->category==AP_VIEWS&&row==AP_VIEW_COVER_ECHO)
    return "Show a blurred copy of the selected cover behind Collections. Off by default.";
  if(s->category==AP_THEMES)return row?
    "Press X to restore the listed theme, including cube colors, finish and glow.":
    "Themes save automatically. Customize each setting afterward.";
  if(s->category==AP_INTERFACE)return (const char *const[]){
    "Choose a glass style for the panels.",
    "Choose the font for menus and library text.",
    "Choose the color of menu text and the selection glow."
  }[row];
  if(s->category==AP_CUBES)return (const char *const[]){
      "Set the color of the floating menu cubes.",
      "Choose clear or frosted glass for menu cubes.",
      "Set the strength of the outline glow.",
      "Use Left / Right to preview how the menu cubes move.",
      "Restore the original menu cube appearance."
    }[row];
  if(s->category==AP_START) {
    if(row==AP_RING)return "Colors the Start-menu ring and ripples.";
    if(row==AP_EXTERIOR)return "Colors the Start-menu orbs' outer glow.";
    if(row==AP_INTERIOR)return "Colors the Start-menu orbs' inner glow and explosions.";
    return "Restore the original Start menu ring and orb colors.";
  }
  if(s->category==AP_BACKGROUND) {
    if(!row)return appearanceRowCount(s)>1?
      "Left / Right chooses a background. Down opens its effects.":
      "Left / Right chooses a background.";
    row--;
    if(s->pending.background==LIBRARY_BACKGROUND_NEO)return (const char *const[]){
      "Change how quickly Neo's characters fall. Normal keeps the original speed.",
      "Choose sparse, normal, or dense rain. Normal keeps the original column count.",
      "Choose Neo's rain color. Green keeps its original appearance."}[row];
    if(s->pending.background==LIBRARY_BACKGROUND_SPACE_FLIGHT)return "Changes save automatically.";
    if(s->pending.background!=LIBRARY_BACKGROUND_ORBS)return "Choose Ambient Orbs, Neo, or Space Flight under Backgrounds.";
    if(row>=4)return "Choose LUNA formations. All off keeps playtime.";
    if(row>=2&&s->pending.orbsAppearance==ORBS_APPEARANCE_PS2_ORIGINAL)return "PS2 original appearance uses its original colors.";
  }
  return "Changes save automatically.";
}
static void appearanceAdjust(void *context,int row,int direction) {
  AppearanceEditor *s=context;s->message=NULL;
  if(s->category==AP_MOTION && !appearanceAnimationCanAdjust(s,row,direction))return;
  if(s->category==AP_THEMES&&row==1&&direction!=0)return;
  if(s->category==AP_CUBES&&row==AP_CUBE_RESET&&direction!=0)return;
  if(s->category==AP_START&&row==AP_RING_RESET&&direction!=0)return;
  if(s->loadError) {
    LunaAppearance recovered;
    s->savedAt=0;
    s->loadError=loadAppearance(s->target,&recovered);
    if(s->loadError) {s->message="Could not read appearance settings";return;}
    s->saved=s->pending=recovered;
    s->theme=appearanceResetThemeIndex(&recovered);
  }
  LunaAppearance candidate=s->pending;
  int selectedTheme=s->theme;
  switch(s->category) {
    case AP_MOTION:appearanceAnimationAdjust(s,&candidate,row,direction);break;
    case AP_THEMES: {
      if(!row) {
        selectedTheme+=direction;
        if(selectedTheme>=LUNA_THEME_COUNT)selectedTheme=LUNA_THEME_LUNA;
        if(selectedTheme<LUNA_THEME_LUNA)selectedTheme=LUNA_THEME_COUNT-1;
      }
      appearanceApplyTheme(&candidate,selectedTheme);
      break;
    }
    case AP_INTERFACE:
      if(row==AP_GLASS)candidate.glassColor=(candidate.glassColor+GLASS_COLOR_COUNT+direction)%GLASS_COLOR_COUNT;
      else if(row==AP_FONT)candidate.font=(candidate.font+UI_FONT_COUNT+direction)%UI_FONT_COUNT;
      else candidate.menuAccent=(candidate.menuAccent+LUNA_ACCENT_COUNT+direction)%LUNA_ACCENT_COUNT;
      break;
    case AP_CUBES: {
      LunaMenuCubes *cubes=&candidate.menuCubes;
      switch(row) {
        case AP_CUBE_COLOR:cubes->color=(cubes->color+LUNA_CUBE_COLOR_COUNT+direction)%LUNA_CUBE_COLOR_COUNT;break;
        case AP_CUBE_FINISH:cubes->finish=(cubes->finish+LUNA_CUBE_FINISH_COUNT+direction)%LUNA_CUBE_FINISH_COUNT;break;
        case AP_CUBE_GLOW:cubes->glow=(cubes->glow+LUNA_CUBE_GLOW_COUNT+direction)%LUNA_CUBE_GLOW_COUNT;break;
        case AP_CUBE_MOTION:cubes->motion=(cubes->motion+LUNA_CUBE_MOTION_COUNT+direction)%LUNA_CUBE_MOTION_COUNT;break;
        case AP_CUBE_RESET:*cubes=(LunaMenuCubes){.motion=LUNA_CUBE_MOTION_NEXUS};break;
      }
      break;
    }
    case AP_START:
      if(row==AP_INTERIOR)candidate.ringOrbInteriorColor=(candidate.ringOrbInteriorColor+LUNA_RING_INTERIOR_COLOR_COUNT+direction)%LUNA_RING_INTERIOR_COLOR_COUNT;
      else if(row==AP_EXTERIOR)candidate.ringEffectsColor=(candidate.ringEffectsColor+LUNA_RING_COLOR_COUNT+direction)%LUNA_RING_COLOR_COUNT;
      else if(row==AP_RING)candidate.ringColor=(candidate.ringColor+LUNA_RING_COLOR_COUNT+direction)%LUNA_RING_COLOR_COUNT;
      else candidate.ringColor=candidate.ringEffectsColor=candidate.ringOrbInteriorColor=LUNA_RING_ORIGINAL;
      break;
    case AP_VIEWS:
      if(!row) {
        UILibraryView current=enabledStartupView(s->startupView,candidate.enabledViews);
        UILibraryView next=cycleStartupView(current,candidate.enabledViews,direction);
        if(next==current)return;
        s->savedAt=0;
        if(saveStartupLibraryView(s->target,next))s->message="Could not save global settings";
        else {s->startupView=next;s->savedAt=uiNowMs();}
        return;
      }
      if(row<AP_VIEW_LAYOUT) {
        uint32_t bit=1U<<lunaViewCycleOrder[row-1];
        if(candidate.enabledViews==bit) {s->message="Keep at least one library view enabled.";return;}
        candidate.enabledViews^=bit;
      } else if(row==AP_VIEW_LAYOUT)candidate.classicOverlap^=1;
      else if(row==AP_VIEW_PS1_CASE)candidate.ps1CaseStyle^=1;
      else if(row==AP_VIEW_PS1_FRAME)candidate.collectionPs1Frame^=1;
      else if(row==AP_VIEW_GAME_LIST)candidate.collectionGameList^=1;
      else candidate.collectionCoverEcho^=1;
      break;
    case AP_BACKGROUND:
      if(!row) {
        candidate.background=(candidate.background+LIBRARY_BACKGROUND_COUNT+direction)%LIBRARY_BACKGROUND_COUNT;
        /* The separately supplied assets are optional. Preserve cycling of
         * existing wallpapers when the stock layer files are unavailable. */
        if(candidate.background==LIBRARY_BACKGROUND_PSBBN_NEXUS && uiNexusAtmospherePrepare())
          candidate.background=(candidate.background+LIBRARY_BACKGROUND_COUNT+direction)%LIBRARY_BACKGROUND_COUNT;
        break;
      }
      row--;
      if(candidate.background==LIBRARY_BACKGROUND_NEO) {
        uint32_t *value=row==0?&candidate.neoSpeed:row==1?&candidate.neoDensity:&candidate.neoColor;
        unsigned count=row==0?NEO_SPEED_COUNT:row==1?NEO_DENSITY_COUNT:NEO_COLOR_COUNT;
        *value=(*value+count+direction)%count;
        break;
      }
      if(candidate.background==LIBRARY_BACKGROUND_SPACE_FLIGHT) {
        int value=(int)(row?candidate.spaceDepth:candidate.spaceSpeed)+direction;
        int maximum=row?4:8;
        if(value<0)value=0;
        if(value>maximum)value=maximum;
        if(row)candidate.spaceDepth=value;else candidate.spaceSpeed=value;
        break;
      }
      if(candidate.background!=LIBRARY_BACKGROUND_ORBS)return;
      if(row==0)candidate.orbsTheme^=1;
      else if(row==1)candidate.orbsAppearance^=1;
      else if(row<4) {
        if(candidate.orbsAppearance==ORBS_APPEARANCE_PS2_ORIGINAL)return;
        uint32_t *color=row==2?&candidate.orbsColor:&candidate.tailsColor;
        *color=(*color+ORBS_COLOR_COUNT+direction)%ORBS_COLOR_COUNT;
      } else {
        if(candidate.orbsTheme!=ORBS_THEME_LUNA)return;
        candidate.orbShapes^=1U<<(row-4);
      }
  }
  if(!memcmp(&candidate,&s->pending,sizeof(candidate)))return;
  candidate.themeBase=selectedTheme;
  s->savedAt=0;
  if(appearancePreview(s,&candidate)) {s->message="Could not preview appearance";return;}
  if(saveAppearance(s->target,&candidate)) {
    s->message=appearancePreview(s,&s->saved)?"Could not restore appearance":"Could not save appearance settings";
    s->pending=s->runtime;
    return;
  }
  s->pending=s->saved=candidate;
  s->theme=selectedTheme;
  s->savedAt=uiNowMs();
}
#include "appearance_workspace.inc"
int uiAppearanceLoop(Target *target) {
  AppearanceEditor state={.target=target};
  // The file browser or another application may have removed the settings.
  resetAppearanceCache();
  state.loadError=loadAppearance(target,&state.saved);
  state.startupView=loadStartupLibraryView(target);
  state.pending=state.runtime=state.saved;
  state.theme=appearanceResetThemeIndex(&state.saved);
  // Empty-library entry has not run the library's appearance initialization.
  int previewError=setLibraryBackground((LibraryBackground)state.saved.background);
  if(setUIFont((UIFont)state.saved.font))previewError=1;
  if(setAmbientOrbsAppearance((AmbientOrbsAppearance)state.saved.orbsAppearance))previewError=1;
  setAmbientOrbsTheme((AmbientOrbsTheme)state.saved.orbsTheme,uiNowMs());
  setAmbientOrbsShapes(state.saved.orbShapes,uiNowMs());
  appearancePreview(&state,&state.saved);
  if(state.loadError)state.message="Could not read appearance settings";
  else if(previewError)state.message="Could not preview appearance";
  appearanceCubeLoop(&state);appearanceReleaseButtons();return 0;
}

enum { DEFAULT_LOGO, DEFAULT_CORE, DEFAULT_STARTUP_VIEW,
       DEFAULT_PS1_CARDS,
       DEFAULT_PS2_CARDS, DEFAULT_COUNT };
typedef struct {
  Target *target;int logo,core;const char *error;
  UILibraryView startupView;
  uint32_t enabledViews;
  int selected;LunaCubePageFocus focus;
} DefaultsEditor;
static const char *defaultsLabel(void *context,int row) {
  (void)context;
  static const char *const labels[] = {"PlayStation 2 logo", "Game core", "Startup view",
      "PlayStation memory cards",
      "PlayStation 2 memory cards"};
  return labels[row];
}
static const char *defaultsValue(void *context,int row) {
  DefaultsEditor *s=context;
  if(row==DEFAULT_STARTUP_VIEW)return lunaNavViewLabel(s->startupView);
  if(row>DEFAULT_STARTUP_VIEW && storageConfigError())return "Unavailable";
  if(row==DEFAULT_PS1_CARDS)return uiPs1VmcSlot1SourceLabel(STORAGE_SETTINGS.ps1CardDefault);
  if(row==DEFAULT_PS2_CARDS)return STORAGE_SETTINGS.ps2VirtualCards?"Virtual cards":"Physical cards";
  return row==DEFAULT_CORE?(s->core?"OPL":"Neutrino"):(s->logo?"On":"Off");
}
static const char *defaultsDescription(void *context,int row) {
  DefaultsEditor *s=context;
  if(row>DEFAULT_STARTUP_VIEW && storageConfigError())return storageConfigProblem();
  if(s->error)return s->error;
  if(row==DEFAULT_STARTUP_VIEW)return "Choose the enabled library view LUNA opens at startup.";
  if(row==DEFAULT_PS1_CARDS) {
    if(STORAGE_SETTINGS.ps1CardDefault==LUNA_PS1_SLOT1_MMCE)
      return "Needs sd2psXtd with PS1 Game ID enabled and an existing channel 1 image for this game.";
    return "Physical PS1 cards use console slot 2 for single-disc USB and exFAT HDD games. Other sources use virtual cards.";
  }
  if(row==DEFAULT_PS2_CARDS && STORAGE_SETTINGS.mmceMode==MMCE_SHARED)
    return storageCardConflict(&STORAGE_SETTINGS) ?
        "MMCE Shared requires physical PS2 cards. Disable file VMCs." : "MMCE Shared uses physical PS2 cards.";
  if(row==DEFAULT_PS2_CARDS)return "Virtual uses shared cards on supported game drives. Per-game slot choices take priority.";
  return row==DEFAULT_CORE?"Default game core. Each game can override it.":"Default PS2 startup logo. Each game can override it.";
}
static void defaultsAdjust(void *context,int row,int direction) {
  DefaultsEditor *s=context;
  if(row==DEFAULT_STARTUP_VIEW) {
    UILibraryView candidate=cycleStartupView(s->startupView,s->enabledViews,direction);
    if(candidate==s->startupView)return;
    if(saveStartupLibraryView(s->target,candidate))s->error="Could not save global settings";
    else {s->startupView=candidate;s->error=NULL;}
    return;
  }
  if(row>DEFAULT_STARTUP_VIEW) {
    if(storageConfigError())return;
    StorageSettings settings=STORAGE_SETTINGS;
    if(row==DEFAULT_PS1_CARDS)
      settings.ps1CardDefault=(settings.ps1CardDefault+(direction<0?LUNA_PS1_SLOT1_DEFAULT-1:1))%LUNA_PS1_SLOT1_DEFAULT;
    else
      settings.ps2VirtualCards^=1;
    if(storageCardConflict(&settings)) {
      s->error=UI_PS2_VMC_SHARED_HELP;
      return;
    }
    s->error=storageSaveCardDefaults(&settings)?"Could not save global settings":NULL;
    return;
  }
  int result=row==DEFAULT_CORE?saveGameCoreOpl(s->target,!s->core):savePS2LogoEnabled(s->target,!s->logo);
  if(result)s->error="Could not save global settings";
  else {if(row==DEFAULT_CORE)s->core^=1;else s->logo^=1;s->error=NULL;}
}
static void defaultsSubmenuBegin(void *context) {
  DefaultsEditor *state=context;
  state->logo=loadPS2LogoEnabled(state->target);state->core=loadGameCoreOpl(state->target);
  state->enabledViews=loadEnabledLibraryViews(state->target);
  state->startupView=enabledStartupView(loadStartupLibraryView(state->target),state->enabledViews);
  state->error=NULL;state->selected=0;
  state->focus=(LunaCubePageFocus){.selected=-1};
}
static void defaultsSubmenuDraw(void *context,float opacity) {
  DefaultsEditor *state=context;
  LunaCubePage page={.title="Defaults",.count=DEFAULT_COUNT,.label=defaultsLabel,
    .value=defaultsValue,.description=defaultsDescription,.adjust=defaultsAdjust,.context=state};
  uiCubeSubmenuPageDraw(&page,state->selected,&state->focus,opacity);
}
static int defaultsSubmenuInput(void *context,int input) {
  DefaultsEditor *state=context;
  if(input&(PAD_CIRCLE|PAD_TRIANGLE|PAD_START))return LUNA_CUBE_SUBMENU_BACK;
  if(input&(PAD_UP|PAD_DOWN|PAD_L1|PAD_R1)) {
    int next=state->selected+((input&(PAD_UP|PAD_L1))?-1:1);
    if(next>=0 && next<DEFAULT_COUNT) {
      if(state->selected>DEFAULT_STARTUP_VIEW)state->error=NULL;
      state->selected=next;
    }
  } else if(input&(PAD_LEFT|PAD_RIGHT|PAD_CROSS))
    defaultsAdjust(state,state->selected,input&PAD_LEFT?-1:1);
  return LUNA_CUBE_SUBMENU_STAY;
}
LunaCubeSubmenu uiDefaultsSubmenu(Target *target) {
  static DefaultsEditor state;
  state.target=target;
  return (LunaCubeSubmenu){.context=&state,.begin=defaultsSubmenuBegin,
      .draw=defaultsSubmenuDraw,.input=defaultsSubmenuInput};
}
