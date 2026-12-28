#include "ui/animation.h"
/* Shared category menus with authored crystal rendering and portal effects. */
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include "ui/appearance.h"
#include "ui/cube_menu.h"
#include "ui/underground.h"
#include "ui/nexus_atmosphere.h"
#define CUBE_PI 3.14159265359f
#define CUBE_PATH_COUNT 7
#define CUBE_SCENE_CAPACITY (LUNA_MENU_VISIBLE_ROWS+1)
// The outgoing row shares a frame with the incoming row during a scroll.
#define CUBE_DRAW_CAPACITY (LUNA_MENU_PANEL_ROWS+1)
#define CUBE_MAGNET_CAPACITY (CUBE_DRAW_CAPACITY+2)
#define NEXUS_TIMER_COUNT 9
#define CUBE_SIDE 56.0f
#define CUBE_CAMERA_RATIO (CUBE_SIDE/40.0f)
typedef struct { float x,y,z; } CubeVec;
static LunaMenuCubes cubeMenuStyle;
typedef struct {
  float entry,exit,time,moveAge,moveDuration;
  float scrollFrom,scroll,listTop,listStep,listLine;
  float cubeTop,cubeStep;
  float roamTop,cubeSide,contentOffsetX,waveSpan,orbitRadiusY;
  // Motion paths repeat independently of the nine possible visible highlights.
  int lightRow[CUBE_DRAW_CAPACITY];
  float light[CUBE_DRAW_CAPACITY],lightFrom[CUBE_DRAW_CAPACITY],lightTarget[CUBE_DRAW_CAPACITY];
  float lightAge[CUBE_DRAW_CAPACITY],lightDuration[CUBE_DRAW_CAPACITY];
  float phase[NEXUS_TIMER_COUNT],spinProgress[NEXUS_TIMER_COUNT];
  float lunarSpin[CUBE_DRAW_CAPACITY];
  float magnetFrom[CUBE_MAGNET_CAPACITY],magnetProgress;
  int magnetFirst;
  int nexusOffset,totalRows;
  float motionRemainder,motionFps;
  unsigned spinning;
  CubeVec cameraTarget;
  uint32_t lastMs;
  int selected,closing,entering;
  int itemCount,firstRow;
  LunaScrollbar scrollbar;
  int settingsRepeat;
  LunaMenuFocus menuFocus;
  float submenuAge;
  int submenuOpen,submenuDirection;
  int submenuWidth;
} CubeMenu;
enum { CUBE_SUBMENU_MS = 1440 };
static float cubeClamp(float v) { return fmaxf(0,fminf(1,v)); }
static float cubeSmooth(float t) {t=cubeClamp(t);return t*t*(3-2*t);}
static float cubeSin(float degrees) { return sinf(degrees*CUBE_PI/180); }
static CubeVec cubeRotation(int i,float seconds) {
  float t=seconds*30,x=0,y=0,z=0;
  switch(i) {
    case 0:x=.05f*t;y=-.15f*t;z=.1f*t;break;
    case 1:x=.05f*t;y=-.1f*t;z=45+.1f*t;break;
    case 2:x=45-.1f*t;y=.15f*t;z=.1f*t;break;
    case 3:x=.1f*t;y=45+.15f*t;z=-.05f*t;break;
    case 4:x=30+.1f*t;y=-.05f*t;z=.1f*t;break;
    case 5:x=.1f*t;y=.142f*t;z=.05f*t;break;
    case 6:x=25+.08f*t;y=-.12f*t;z=.06f*t;break;
  }
  return (CubeVec){x*CUBE_PI/180,y*CUBE_PI/180,z*CUBE_PI/180};
}
#include "cube_motion.inc"
static CubeVec cubeRowPosition(const CubeMenu *m,int row,float scroll) {
  return cubeFormationPosition(m,row,scroll,0);
}
/* Nexus top_camera INTO / BACK use mode 6 followed by a resting Hermite.
 * top_list unlocks after one second in both directions. Fit the first second
 * of the two-second BACK curve to that window so the parent settles on time. */
static float cubeDollyProgress(int back,int fps,int frame) {
  if(frame>=fps)return 1;
  float rate=1/(((back?2:1)*fps-5)*.333333f+2.2f);
  float u=0;
  for(int i=1;i<=frame;i++) {
    float gain=back?1:fminf(1,.5f+2.0f*i/fps);
    u+=(1-u)*rate*gain;
  }
  if(back)u/=1-powf(1-rate,fps);
  return cubeSmooth(u);
}
static int cubeMotionSlots(void) {
  if(cubeMenuStyle.motion==LUNA_CUBE_MOTION_LUNAR_ORBIT)return CUBE_DRAW_CAPACITY;
  return cubeMenuStyle.motion==LUNA_CUBE_MOTION_NEXUS?NEXUS_TIMER_COUNT:CUBE_SCENE_CAPACITY;
}
/* top_list 0x883c/0xb708/0xb804: selection advances the existing motion
 * timer by 1000 times the change in native mode-6 progress. Evaluate its
 * stateful recurrence at the video cadence, retaining fractional ticks. */
static void cubeMotionStep(CubeMenu *m,float milliseconds) {
  float tick=1000/m->motionFps,seconds=1/m->motionFps;
  float coefficient=1/((3*m->motionFps-5)*.333333f+2.2f);
  int slots=cubeMotionSlots();
  int lunar=cubeMenuStyle.motion==LUNA_CUBE_MOTION_LUNAR_ORBIT;
  int nexus=cubeMenuStyle.motion==LUNA_CUBE_MOTION_NEXUS;
  m->motionRemainder+=milliseconds;
  while(m->motionRemainder>=tick) {
    m->motionRemainder-=tick;
    if(lunar && !m->spinning)continue;
    for(int i=0;i<slots;i++) {
      float boost=0;
      if(m->spinning&(1U<<i)) {
        float previous=m->spinProgress[i];
        /* Native 3000 ms exponent startup clamps its ramp factor to one. */
        m->spinProgress[i]+=(1-previous)*coefficient;
        boost=(m->spinProgress[i]-previous)*1000;
        if(boost<.5f) {m->spinning&=~(1U<<i);boost=0;}
      }
      // Lunar Orbit keeps the ring on its own clock. Only the cube turns faster.
      if(lunar)m->lunarSpin[i]+=seconds*boost;
      else {
        m->phase[i]+=seconds*(1+boost);
        if(nexus && m->phase[i]>=1000)m->phase[i]=0;
      }
    }
  }
}
static void cubeSpin(CubeMenu *m) {
  if(lunaAnimationInstant(LUNA_ANIM_MENU_MOVE)) {m->spinning=0;return;}
  int index=m->selected%cubeMotionSlots();
  m->spinProgress[index]=0;
  m->spinning|=1U<<index;
}
static int cubeNexusOffset(uint32_t now) {
  // top_list 0x77a4: seconds within the minute minus the tens digit.
  time_t clockNow=time(NULL);
  int second=clockNow<0?(now/1000)%60:clockNow%60;
  return second-second/10;
}
static void cubeInit(CubeMenu *m,uint32_t now,int selected,float fps) {
  memset(m,0,sizeof(*m));m->lastMs=now;m->selected=selected;
  m->roamTop=CUBE_ROAM_TOP;
  m->waveSpan=CUBE_ROAM_BOTTOM-CUBE_ROAM_TOP-84;
  m->orbitRadiusY=110;
  if(cubeMenuStyle.motion==LUNA_CUBE_MOTION_NEXUS)m->nexusOffset=cubeNexusOffset(now);
  m->motionFps=fps;
  m->magnetProgress=1;
  m->moveAge=m->moveDuration=150;
  for(int i=0;i<CUBE_DRAW_CAPACITY;i++) {
    m->lightRow[i]=i==selected%CUBE_DRAW_CAPACITY?selected:-1;
    m->lightTarget[i]=m->lightRow[i]==selected;
    m->lightDuration[i]=150;
  }
  cubeSpin(m);
}
int uiMenuFirstRow(int first,int visible,int selected,int count) {
  if(count<=visible)return 0;
  if(first<0)first=0;
  if(first>count-visible)first=count-visible;
  if(selected<first)return selected;
  if(selected>=first+visible)return selected-visible+1;
  return first;
}
static void cubeSelect(CubeMenu *m,int selected,int count) {
  if(m->closing)return;
  if(cubeMenuStyle.motion==LUNA_CUBE_MOTION_MAGNETIC) {
    // Preserve the visible rows and both neighbors that pull on the edges.
    // Absolute row indices keep recycled slots from inheriting old weights.
    int first=(int)m->scroll;
    if(first>0)first--;
    float u=cubeSmooth(m->magnetProgress);
    for(int row=first;row<first+CUBE_MAGNET_CAPACITY;row++)
      m->magnetFrom[row%CUBE_MAGNET_CAPACITY]=cubeAttraction(m,row,u);
    m->magnetFirst=first;
    m->magnetProgress=0;
  }
  m->firstRow=uiMenuFirstRow(m->firstRow,m->itemCount,selected,count);
  m->selected=selected;
  // A page jump or another press during a glide can skip several rows.
  // Only slide the last interval, keeping the target in the drawn window.
  m->scroll=fminf(m->firstRow+1,fmaxf(m->firstRow-1,m->scroll));
  m->moveAge=0;m->moveDuration=m->settingsRepeat?80:150;
  m->scrollFrom=m->scroll;
  cubeSpin(m);
  int slot=selected%CUBE_DRAW_CAPACITY;
  if(m->lightRow[slot]!=selected) {
    m->lightRow[slot]=selected;
    m->light[slot]=0;
    m->lunarSpin[slot]=0;
  }
  for(int i=0;i<CUBE_DRAW_CAPACITY;i++) {
    m->lightFrom[i]=m->light[i];m->lightTarget[i]=i==slot;
    m->lightAge[i]=0;m->lightDuration[i]=m->lightTarget[i]?150:200;
  }
}
static void cubeScrollMove(CubeMenu *m,int count,int offset) {
  int next=m->selected+offset;
  if(next<0)next=0;
  if(next>=count)next=count-1;
  if(next==m->selected||m->closing)return;
  cubeSelect(m,next,count);
}
static void cubeClose(CubeMenu *m,int entering) {
  m->closing=1;m->entering=entering;m->exit=0;
  // A quick confirm may precede the end of the selection glide.
  int original=cubeMenuStyle.motion==LUNA_CUBE_MOTION_ORIGINAL;
  CubeVec p=cubeFormationPosition(m,m->selected,m->firstRow,1);
  /* camera.bnx: lateral offset 96, vertical -4, near destination z+260.
   * Camera/root handedness is expressed in our projection coordinates. */
  float ratio=original?CUBE_CAMERA_RATIO:cubeMotionSide(m)/40;
  m->cameraTarget=(CubeVec){-p.x-96*ratio,p.y-4*ratio,500+p.z-260*ratio};
}
static void cubeStep(CubeMenu *m,uint32_t now) {
  uint32_t dt=now-m->lastMs;m->lastMs=now;
  if(dt>250)return;
  if(cubeMenuStyle.motion==LUNA_CUBE_MOTION_MAGNETIC && m->magnetProgress<1) {
    if(lunaAnimationInstant(LUNA_ANIM_MENU_MOVE)||lunaAnimationEffects()<=0)m->magnetProgress=1;
    else if(!m->submenuOpen)m->magnetProgress=fminf(1,m->magnetProgress+dt/600.0f);
  }
  m->entry=fminf(500,m->entry+lunaAnimationStep(LUNA_ANIM_MENU_ENTRY,dt,500));
  if(m->closing)m->exit+=lunaAnimationStep(m->entering?LUNA_ANIM_MENU_ENTRY:LUNA_ANIM_MENU_EXIT,dt,m->entering?1440:500);
  else if(!m->submenuOpen && lunaAnimationEffects()>0) {
    m->time+=dt*.001f;
    if(cubeMenuStyle.motion==LUNA_CUBE_MOTION_ORIGINAL ||
       cubeMenuStyle.motion==LUNA_CUBE_MOTION_LUNAR_ORBIT ||
       cubeMenuStyle.motion==LUNA_CUBE_MOTION_NEXUS)cubeMotionStep(m,dt);
  }
  if(m->submenuDirection) {
    m->submenuAge=fmaxf(0,fminf(CUBE_SUBMENU_MS,
        m->submenuAge+lunaAnimationStep(m->submenuDirection>0?LUNA_ANIM_MENU_ENTRY:LUNA_ANIM_MENU_EXIT,dt,CUBE_SUBMENU_MS)*m->submenuDirection));
    if((m->submenuDirection<0 && m->submenuAge==0) ||
       (m->submenuDirection>0 && m->submenuAge==CUBE_SUBMENU_MS)) {
      m->submenuDirection=0;
      if(m->submenuAge==0)m->submenuOpen=0;
    }
  }
  m->moveAge=fminf(m->moveDuration,m->moveAge+lunaAnimationStep(LUNA_ANIM_MENU_MOVE,dt,m->moveDuration));
  float u=lunaAnimationEffects()>0?cubeClamp(m->moveAge/m->moveDuration):1;
  m->scroll=m->scrollFrom+(m->firstRow-m->scrollFrom)*u;
  for(int i=0;i<CUBE_DRAW_CAPACITY;i++) {
    m->lightAge[i]+=lunaAnimationStep(LUNA_ANIM_MENU_MOVE,dt,m->lightDuration[i]);
    float a=cubeClamp(m->lightAge[i]/m->lightDuration[i]);
    m->light[i]=m->lightFrom[i]+(m->lightTarget[i]-m->lightFrom[i])*a;
  }
}
#include "ui/view_internal.h"
#include "ui/pad.h"
#include "ui/language.h"
#include <libpad.h>
#include <dmaKit.h>
#include <unistd.h>
static int cubeBackdropOnly;
static int cubePageSceneOnly;
static CubeMenu *activeCubeMenu;

void uiCubeMenuSetAppearance(const LunaMenuCubes *style) {
  unsigned previous=cubeMenuStyle.motion;
  if(activeCubeMenu && style->motion==LUNA_CUBE_MOTION_NEXUS &&
      previous!=LUNA_CUBE_MOTION_NEXUS)
    activeCubeMenu->nexusOffset=cubeNexusOffset(uiNowMs());
  cubeMenuStyle=*style;
  // Switching presets in Appearance must not replay spins queued by other rows.
  if(activeCubeMenu && previous!=style->motion &&
      (previous==LUNA_CUBE_MOTION_LUNAR_ORBIT || style->motion==LUNA_CUBE_MOTION_LUNAR_ORBIT)) {
    activeCubeMenu->spinning=0;
    cubeSpin(activeCubeMenu);
  }
}

#include "cube_draw.inc"

static void cubeMotionPreview(float opacity) {
  // Use an independent menu so the demo cannot move the open hub's portal.
  static CubeMenu demo;
  static uint32_t preset,selectedAt;
  const int count=LUNA_MENU_VISIBLE_ROWS;
  uint32_t now=uiNowMs();
  if(!demo.itemCount || preset!=cubeMenuStyle.motion || now-demo.lastMs>250) {
    cubeInit(&demo,now,0,gsGlobal->Mode==GS_MODE_PAL?50:60);
    demo.totalRows=demo.itemCount=count;demo.cubeSide=CUBE_SIDE;
    if(activeCubeMenu)demo.nexusOffset=activeCubeMenu->nexusOffset;
    preset=cubeMenuStyle.motion;selectedAt=now;
  }
  // Give the magnetic transfer time to finish and show the settled orbit.
  uint32_t interval=(preset==LUNA_CUBE_MOTION_ORIGINAL || preset==LUNA_CUBE_MOTION_LUNAR_ORBIT)?2000:
      preset==LUNA_CUBE_MOTION_MAGNETIC?8000:0;
  if(interval && lunaAnimationEffects()>0 && now-selectedAt>=interval) {
    cubeSelect(&demo,(demo.selected+1)%count,count);
    selectedAt=now;
  }
  cubeStep(&demo,now);
  CubeGlass samples[LUNA_MENU_VISIBLE_ROWS];
  int order[LUNA_MENU_VISIBLE_ROWS];
  const CubeVec camera={0};
  // Scale the projected group as a whole, leaving space for the halo.
  if(preset==LUNA_CUBE_MOTION_NEXUS) {
    // Seven-row Nexus paths, including the rotating corners, span
    // x=287..687 and y=-56..573 before clipping to the menu viewport.
    cubeSceneScale=.35f;
    cubeSceneOffsetX=405-487*cubeSceneScale;
    cubeSceneOffsetY=241-258.5f*cubeSceneScale;
  } else if(preset==LUNA_CUBE_MOTION_ORIGINAL) {
    cubeSceneScale=.56f;
    cubeSceneOffsetX=405-476*cubeSceneScale;
    cubeSceneOffsetY=240-230*cubeSceneScale;
  } else {
    cubeSceneScale=.52f;
    cubeSceneOffsetX=405-470*cubeSceneScale;
    float centerY=preset==LUNA_CUBE_MOTION_MAGNETIC?(demo.roamTop+CUBE_ROAM_BOTTOM)*.5f:240.0f;
    cubeSceneOffsetY=240-centerY*cubeSceneScale;
  }
  for(int i=0;i<count;i++)cubeGlassBuild(&samples[i],i,&demo,camera,opacity);
  cubeSortScene(samples,order,count);
  crystalHub=1;
  if(!crystalDrawScene(samples,order,count,camera,demo.selected,0)) {
    for(int i=0;i<count;i++)cubeGlassDraw(&samples[order[i]],camera);
  }
  crystalHub=0;
  cubeSceneScale=1;cubeSceneOffsetX=cubeSceneOffsetY=0;
}

static void cubeMaterialPreview(float opacity) {
  const float centerX=405,side=41,extent=43;
  const CubeVec camera={0},angles={.34f,.53f,.14f},size={side,side,side};
  CubeGlass samples[2];
  const int order[2]={0,1};
  for(int selected=0;selected<2;selected++) {
    const float centerY=168+selected*120;
    // Identical lines under each sample make refraction easy to compare.
    for(int line=0;line<3;line++) {
      float y=centerY-13+line*12;
      gsKit_prim_sprite(gsGlobal,cubeSX(329),cubeSY(y),cubeSX(481),cubeSY(y+1.5f),6,
          cubeColor(94,120,154,.32f*opacity));
    }
    samples[selected]=(CubeGlass){.position={320-centerX,240-centerY,0}, .depth=500, .side=side,
      .left=centerX-extent, .top=centerY-extent, .width=2*extent, .height=2*extent,
      .fade=opacity, .highlight=selected, .style=&cubeMenuStyle};
    cubeGlassBuildFaces(&samples[selected],angles,size,camera,0);
  }
  if(!crystalDrawScene(samples,order,2,camera,1,0)) {
    for(int i=0;i<2;i++)cubeGlassDraw(&samples[i],camera);
  }
}

void uiCubeAppearancePreviewDraw(float opacity,int motion) {
  if (!cubeWorkReady || opacity <= 0) return;
  const char *const labels[] = {"Idle", "Selected"};
  const GSTEST savedTest = *gsGlobal->Test;
  const uint64_t savedBlend = gsGlobal->PrimAlpha;
  const int savedAlpha = gsGlobal->PrimAlphaEnable, savedPabe = gsGlobal->PABE;
  const CubeGlass *savedScene = cubeRenderScene;
  gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
  gsKit_set_test(gsGlobal, GS_ATEST_OFF);
  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0,1,0,1,0), 0);
  gsKit_prim_sprite(gsGlobal,cubeSX(304),cubeSY(109),cubeSX(506),cubeSY(373),6,
      glassPresetColor(2,4,8,(int)(128*opacity)));
  if(motion)cubeMotionPreview(opacity);
  else cubeMaterialPreview(opacity);
  cubeRenderScene=savedScene;
  cubeRestoreGlassState();
  gsKit_set_primalpha(gsGlobal,savedBlend,savedPabe);
  gsGlobal->PrimAlphaEnable=savedAlpha;
  *gsGlobal->Test=savedTest;
  gsKit_set_test(gsGlobal,savedTest.ZTE?GS_ZTEST_ON:GS_ZTEST_OFF);
  gsKit_set_test(gsGlobal,savedTest.ATE?GS_ATEST_ON:GS_ATEST_OFF);
  if(!motion)for(int selected=0;selected<2;selected++) {
    float y=204+selected*120;
    drawTextWindow((int)cubeSX(304),(int)cubeSY(y),(int)cubeSX(506),
        (int)cubeSY(y+30),7,cubeColor(222,235,251,opacity),ALIGN_HCENTER,lunaText(labels[selected]));
  }
}

static const LunaCubeHub *activeCubeHub;
static const LunaCubeSubmenu *activeCubeSubmenu;
static const char *activeCubeStatus;
static int activeCubeConfirm;
#include "cube_quick_glass.inc"

void uiCubeGenreBegin(void) {
  uiCubePanelGlassClose();
  cubeMaterialInit(GLASS_COLOR_ORIGINAL);
}
void uiCubeGenreEnd(void) { cubeMaterialClose(); }
void uiCubeGenreDraw(const LunaGenreCrystal *crystals,int count,float sceneScale) {
  /* Reuse the existing native-derived crystal material/geometry passes.
   * Existing hub construction, material choices and animation remain untouched. */
  GSTEST savedTest=*gsGlobal->Test;
  uint64_t savedBlend=gsGlobal->PrimAlpha;
  int savedAlpha=gsGlobal->PrimAlphaEnable,savedPabe=gsGlobal->PABE;
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);gsKit_set_test(gsGlobal,GS_ATEST_OFF);
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  cubeWorkReady=uiBorrowBackgroundWorkPages(cubeWork);
  cubeSceneScale=sceneScale;cubeSceneOffsetX=320*(1-sceneScale);cubeSceneOffsetY=240*(1-sceneScale);
  for(int i=0;i<count;i++) {
    const LunaGenreCrystal *c=&crystals[i];
    CubeGlass s={.style=&cubeMenuStyle};CubeVec camera={0,0,0};
    /* Original camera at Z=600; the shared adapter's camera is at Z=-500. */
    s.position=(CubeVec){-c->x,c->y,100-c->z};
    /* Native SetRot composes Ry*Rx*Rz. Express that same matrix in the
     * existing crystal renderer's Rz*Ry*Rx representation. */
    float cx=cosf(c->rx),sx=sinf(c->rx),cy=cosf(c->ry),sy=sinf(c->ry);
    float cz=cosf(c->rz),sz=sinf(c->rz);
    s.rotation=cubePrepareRotation((CubeVec){atan2f(sy*sz+cy*sx*cz,cy*cx),
        asinf(fmaxf(-1,fminf(1,sy*cz-cy*sx*sz))),atan2f(cx*sz,cy*cz+sy*sx*sz)});
    s.depth=600-c->z;s.highlight=c->highlight?.65f:.20f;
    /* Use Game Options' shared silver-blue reflections and white gloss
     * without the channel's extra blue tint or inactive-cube darkening.
     * Keep the genre-specific refraction animation enabled separately. */
    s.nativeTint=1;s.tint=(CubeVec){1,1,1};
    s.rff0=c->rff0;s.rff1=c->rff1;
    const float side=140,radius=side*.8660254038f;
    s.fade=c->alpha*cubeClamp((s.depth-16)/radius-1);
    if(s.fade<=0)continue;
    CubePoint center=cubeProject(s.position,camera);
    s.width=s.height=2*radius*500*sceneScale/fmaxf(16,s.depth-radius);
    s.left=fmaxf(0,center.x-s.width*.5f);s.top=fmaxf(0,center.y-s.height*.5f);
    float right=fminf(640,center.x+s.width*.5f),bottom=fminf(480,center.y+s.height*.5f);
    s.width=right-s.left;s.height=bottom-s.top;
    if(s.width<=0||s.height<=0)continue;
    for(int f=0;f<6;f++) {
      CubeGlassFace *face=&s.face[f];const float *n=cubeUnitMesh[f][0]+3;
      face->normal=cubeRotate((CubeVec){n[0],n[1],n[2]},&s.rotation);
      CubeVec fc={0};
      for(int j=0;j<4;j++) {
        const float *v=cubeUnitMesh[f][j];
        CubeVec q=cubeRotate((CubeVec){side*v[0],side*v[1],side*v[2]},&s.rotation);
        face->v[j]=(CubeVec){q.x+s.position.x,q.y+s.position.y,q.z+s.position.z};
        fc.x+=face->v[j].x*.25f;fc.y+=face->v[j].y*.25f;fc.z+=face->v[j].z*.25f;
      }
      face->front=face->normal.x*(-fc.x)+face->normal.y*(-fc.y)+face->normal.z*(-500-fc.z);
      if(face->front>0)s.visible|=1U<<f;
    }
    cubeGlassDraw(&s,camera);
  }
  cubeRestoreGlassState();
  cubeSceneScale=1;cubeSceneOffsetX=cubeSceneOffsetY=0;
  gsKit_set_primalpha(gsGlobal,savedBlend,savedPabe);gsGlobal->PrimAlphaEnable=savedAlpha;
  *gsGlobal->Test=savedTest;
  gsKit_set_test(gsGlobal,savedTest.ZTE?GS_ZTEST_ON:GS_ZTEST_OFF);
  gsKit_set_test(gsGlobal,savedTest.ATE?GS_ATEST_ON:GS_ATEST_OFF);
}

void uiCubeHubDrawBackdrop(void) {
  int saved=cubeBackdropOnly;
  cubeBackdropOnly=1;
  if(activeCubeMenu)cubeDraw(activeCubeMenu,activeCubeStatus,activeCubeConfirm,
                             activeCubeHub,activeCubeSubmenu,0,NULL,NULL);
  cubeBackdropOnly=saved;
}

void uiCubeHubPageDraw(const LunaCubePage *page,int selected,LunaCubePageFocus *focus) {
  int saved=cubePageSceneOnly;
  cubePageSceneOnly=1;
  uiCubeHubDrawBackdrop();
  cubePageSceneOnly=saved;
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
  uiCubeSubmenuPageDraw(page,selected,focus,1);
}

static void cubeHubClose(void) {
  activeCubeMenu=NULL;activeCubeHub=NULL;activeCubeSubmenu=NULL;
  nexusScrollbarClose();
  cubeMaterialClose();
  uiMenuFocusClose();
  uiMenuTextClose();
}

int uiCubeMenuRepeating(void) {
  return activeCubeMenu && activeCubeMenu->settingsRepeat;
}

// Nexus top_list repeats after 12/10 frames and then every 6/5 (NTSC/PAL).
// A tab change, picker or other command disarms the held direction.
int uiMenuRepeatInput(int held,int input,int *frames,int fps) {
  int direction=held&(PAD_UP|PAD_DOWN);
  if(!direction || direction==(PAD_UP|PAD_DOWN) || (input&~direction))*frames=0;
  else if(input&direction)*frames=fps/5;
  else if(*frames>0 && --*frames==0) {
    *frames=fps/10;
    return direction;
  }
  return 0;
}

static void cubeHubLayout(CubeMenu *m,const LunaCubeHub *hub,const char *status) {
  // Titled top_list reserves at least four intervals and centers them at y=261.
  m->totalRows=hub->count;
  m->itemCount=uiMenuPanelRows(hub->count);
  int intervals=m->itemCount>5?m->itemCount-1:4;
  int line=getFontLineHeight();
  float unitsPerPixel=480.0f/gsGlobal->Height;
  m->listLine=line*unitsPerPixel;
  m->listStep=.0583f*480;
  m->listTop=261-(intervals*m->listStep+m->listLine)*.5f;
  m->firstRow=uiMenuFirstRow(hub->firstRow?*hub->firstRow:0,m->itemCount,m->selected,hub->count);
  m->scroll=m->scrollFrom=m->firstRow;
  m->cubeSide=hub->settingsLayout?63.0f:CUBE_SIDE;
  if(hub->subtitle)m->roamTop=144;
  else if(status)m->roamTop=100;
  m->contentOffsetX=hub->settingsLayout?-7.0f:0;
  // Keep Wave centered at y=240. Leave room for the rotating ends and glow
  // below the title at y=124 and above the help text at y=398.
  if(hub->subtitle)m->waveSpan=2*(240-124-56);
  else if(hub->description)m->waveSpan=2*(398-240-64);
  else if(status)m->waveSpan=CUBE_ROAM_BOTTOM-m->roamTop-84;
  // Lunar Orbit's nearest cubes need extra clearance above the help text.
  if(hub->subtitle)m->orbitRadiusY=60;
  else if(hub->description)m->orbitRadiusY=77;
  else if(status)m->orbitRadiusY=94;

  // Keep the Original crystal formations independent of the shared text column.
  if(hub->settingsLayout) {
    m->cubeTop=126;
    m->cubeStep=220.0f/intervals;
  } else if(hub->scrollable) {
    int top=(int)cubeSY(167),step=line+line/3;
    if(m->itemCount>1) {
      int fit=((int)cubeSY(352)-top-line)/(m->itemCount-1);
      if(fit<step)step=fit;
    }
    m->cubeTop=top*unitsPerPixel;
    m->cubeStep=step*unitsPerPixel;
  }
}

static void cubePresent(void) {
  gsKit_queue_exec(gsGlobal);gsKit_finish();gsKit_sync_flip(gsGlobal);usleep(1000);
}

static void cubeHubDolly(CubeMenu *parent,const LunaCubeHub *hub,const char *status,
                         CubeMenu *child,const LunaCubeHub *list,int back) {
  if(lunaAnimationInstant(back?LUNA_ANIM_MENU_EXIT:LUNA_ANIM_MENU_ENTRY))return;
  uint32_t start=uiNowMs();
  if(back)nexusScrollbarExit(&child->scrollbar,start);
  parent->lastMs=child->lastMs=start;
  const int animateWallpaper=uiNexusAtmosphereActive();
  CubeVec backgroundDestination={0,0,0};
  if(animateWallpaper) {
    const CubeVec p=cubeRowPosition(parent,parent->selected,parent->firstRow);
    backgroundDestination=(CubeVec){-p.x,p.y,500+p.z-20*cubeMotionSide(parent)/25};
  }
  for(;;) {
    uint32_t now=uiNowMs(),elapsed=now-start;
    cubeStep(parent,now);
    cubeStep(child,now);
    if(elapsed>=1000)break;
    int fps=(int)parent->motionFps;
    float u=cubeDollyProgress(back,fps,elapsed*fps/1000);
    float travel=back?1-u:u;
    // Both scenes share one wallpaper path through the transition. Ease at
    // both ends independently of the foreground camera's two local origins.
    float progress=elapsed/1000.0f;
    float reach=4*progress*(1-progress);
    reach*=reach;
    const CubeVec wallpaperPose={backgroundDestination.x*reach,
        backgroundDestination.y*reach,backgroundDestination.z*reach};
    // One scene per frame. Switch lists as the selected cube passes the near plane.
    const float split=.78f;
    if(travel<split)cubeDraw(parent,status,0,hub,NULL,travel/split,back?child:NULL,&wallpaperPose);
    else cubeDraw(child,NULL,0,list,NULL,(travel-1)/(1-split),NULL,&wallpaperPose);
    cubePresent();
  }
}

int uiCubeHubLoop(int *selected,const char *status,const LunaCubeHub *hub) {
  static CubeMenu menu,child;
  LunaCubeHub list;
  if(!hub||!hub->labels||hub->count<1)return -1;
  // Page jumps are for standalone lists.
  const int scrollShortcuts=hub->scrollable&&!hub->submenuCount;
  uiCubePanelGlassClose();
  int initial=*selected;
  if(initial<0||initial>=hub->count)initial=0;
  cubeInit(&menu,uiNowMs(),initial,gsGlobal->Mode==GS_MODE_PAL?50:60);
  cubeHubLayout(&menu,hub,status);
  *selected=initial;
  cubeMaterialInit(GLASS_COLOR_ORIGINAL);
  crystalReady=uiBorrowCubeGlassMaps(&crystalBump,&crystalReflection,&crystalScratch);
  int previous=pollInput(),destination=-1,confirm=0;
  const LunaCubeSubmenu *submenu=NULL;
  int repeatFrames=0;
  for(;;) {
    int inList=submenu && submenu->list;
    CubeMenu *shown=inList?&child:&menu;
    int wasSubmenuOpen=menu.submenuOpen;
    cubeStep(shown,uiNowMs());
    if(wasSubmenuOpen&&!menu.submenuOpen) {
      if(submenu->end)submenu->end(submenu->context);
      submenu=NULL;
    }
    *selected=menu.selected;
    if(hub->firstRow)*hub->firstRow=menu.firstRow;
    activeCubeMenu=shown;activeCubeHub=inList?&list:hub;activeCubeSubmenu=inList?NULL:submenu;
    activeCubeStatus=inList?NULL:status;activeCubeConfirm=confirm;
    int sceneReady=cubeDraw(shown,activeCubeStatus,confirm,activeCubeHub,activeCubeSubmenu,0,NULL,NULL);
    cubePresent();
    int held=pollInput(),input=held&~previous;previous=held;
    int repeated=0;
    if(menu.submenuDirection || menu.closing || confirm)repeatFrames=0;
    else repeated=uiMenuRepeatInput(held,input,&repeatFrames,(int)menu.motionFps);
    shown->settingsRepeat=repeated!=0;
    input|=repeated;
    if(menu.submenuOpen || inList) {
      if(menu.submenuDirection)continue;
      int result=submenu->input(submenu->context,input);
      /* Resample after actions that may open a blocking dialog. Idle frames
       * keep their original sample so a new press cannot be swallowed. */
      if(input)previous=pollInput();
      if(result==LUNA_CUBE_SUBMENU_BACK) {
        if(inList) {
          cubeHubDolly(&menu,hub,status,&child,&list,1);
          nexusScrollbarClose();
          if(submenu->end)submenu->end(submenu->context);
          submenu=NULL;previous=pollInput();repeatFrames=0;
        } else menu.submenuDirection=-1;
      } else if(result==LUNA_CUBE_SUBMENU_DONE) {
        if(submenu->end)submenu->end(submenu->context);
        cubeHubClose();return menu.selected;
      } else if(inList && input) {
        int row=submenu->list(submenu->context,&list);
        if(child.totalRows!=list.count || child.selected!=row) {
          child.totalRows=list.count;
          cubeSelect(&child,row,list.count);
        }
      }
      continue;
    }
    if(menu.closing) {
      if(menu.exit>=(menu.entering?1440:500)&&sceneReady) {cubeHubClose();return destination;}
      continue;
    }
    if(hub->input) {
      int result=hub->input(hub->context,input);
      if(input)previous=pollInput();
      if(result==LUNA_CUBE_SUBMENU_DONE) {cubeHubClose();return menu.selected;}
    }
    if(confirm) {
      if(input&(PAD_CIRCLE|PAD_TRIANGLE|PAD_START))confirm=0;
      else if(input&PAD_CROSS) {destination=menu.selected;cubeClose(&menu,1);}
    } else if(input&(PAD_CIRCLE|PAD_TRIANGLE|PAD_START)) {
      destination=-1;cubeClose(&menu,0);
    } else if(scrollShortcuts && (input&(PAD_L2|PAD_R2)))
      cubeScrollMove(&menu,hub->count,input&PAD_L2?-menu.itemCount:menu.itemCount);
    else if(input&(PAD_UP|PAD_LEFT|PAD_L1))cubeScrollMove(&menu,hub->count,-1);
    else if(input&(PAD_DOWN|PAD_RIGHT|PAD_R1))cubeScrollMove(&menu,hub->count,1);
    else if(input&PAD_CROSS) {
      if(menu.selected==hub->confirmRow)confirm=1;
      else if(menu.selected<hub->submenuCount&&hub->submenus&&
              (hub->submenus[menu.selected].draw||hub->submenus[menu.selected].list)&&
              hub->submenus[menu.selected].input) {
        submenu=&hub->submenus[menu.selected];
        if(submenu->begin)submenu->begin(submenu->context);
        if(submenu->list) {
          int row=submenu->list(submenu->context,&list);
          cubeInit(&child,uiNowMs(),row,menu.motionFps);
          cubeHubLayout(&child,&list,NULL);
          child.entry=500;
          cubeHubDolly(&menu,hub,status,&child,&list,0);
          previous=pollInput();repeatFrames=0;
        } else {
          menu.submenuWidth=submenu->paneWidth;
          menu.submenuOpen=1;menu.submenuDirection=1;menu.submenuAge=0;
        }
      }
      else {destination=menu.selected;cubeClose(&menu,1);}
    }
    *selected=menu.selected;
  }
}

int uiCubeSettingsLoop(int *selected,const char *status,
                       const LunaCubeSubmenu submenus[LUNA_SETTINGS_SUBMENU_COUNT]) {
  static const char *const labels[]={"Memory Cards","Storage",
    "Display","Defaults","PS2 IGR Return","About LUNA","Exit LUNA","Power Off"};
  static const int actions[]={LUNA_CUBE_VMC,LUNA_CUBE_STORAGE,
      LUNA_CUBE_DISPLAY,LUNA_CUBE_DEFAULTS,LUNA_CUBE_IGR_RETURN,
      LUNA_CUBE_ABOUT,LUNA_CUBE_EXIT,LUNA_CUBE_SHUTDOWN};
  const int count=sizeof(actions)/sizeof(actions[0]);
  const LunaCubeHub hub={.title="System Configuration",.labels=labels,.count=count,
    .submenus=submenus,.submenuCount=LUNA_SETTINGS_SUBMENU_COUNT,
    .confirmRow=count-1,.confirmText="Power off the console?",
    .logo=CUBE_LOGO_SETTINGS,.scrollable=1,.settingsLayout=1};
  int row=uiCubeHubLoop(selected,status,&hub);
  return row<0?LUNA_CUBE_BACK:actions[row];
}
