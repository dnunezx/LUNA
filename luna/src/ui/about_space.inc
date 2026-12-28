// About LUNA uses the credits clock for every pose. No frame counters or
// global random state: a paused frame and a replay show the same sky.
#include "ui/cube_menu.h"

static void creditCrystals(float t) {
  static const struct {float start, span, x, y, dx, dy, side;} paths[] = {
      {0, 12, 54, 232, 107, -166, 36},
      {3, 13, 548, 264, -100, -206, 29},
      {8, 12, 252, 134, 117, -73, 21},
      {12, 8, 48, 197, 83, 86, 26}
  };
  LunaGenreCrystal scene[4];
  int count = 0;
  for (int i = 0; i < 4; i++) {
    float p = (t - paths[i].start) / paths[i].span;
    if (p <= 0 || p >= 1) continue;
    // The shared crystal camera projects a 140-unit cube at focal length 500.
    float depth = 70000 / (paths[i].side*(1.1f-.35f*p));
    float x = paths[i].x + p*paths[i].dx, y = paths[i].y + p*paths[i].dy;
    scene[count++] = (LunaGenreCrystal){
        .x=(x-320)*depth/500, .y=(240-y)*depth/500, .z=600-depth,
        .rx=.32f*t+i, .ry=(i&1 ? -.48f : .46f)*t+i, .rz=.18f*t,
        .alpha=.83f*creditFade(p*6)*creditFade((1-p)*6), .rff0=1, .rff1=1};
  }
  if (count) uiCubeGenreDraw(scene,count,1);
}

// Taper the light along the trail as well as across it. A faint wider
// triangle keeps thin moving streaks visible on alternate interlaced fields.
static void creditStreak(float x, float y, float dx, float dy, float width, int alpha) {
  float k = width/sqrtf(dx*dx + dy*dy);
  uint64_t edge = GS_SETREG_RGBA(61, 147, 255, 0);
  for (int i = 0; i < 2; i++) {
    uint64_t head = i ? GS_SETREG_RGBA(205,241,255,alpha) :
                        GS_SETREG_RGBA(64,162,255,alpha/4);
    float a = dy*k, b = -dx*k;
    gsKit_prim_triangle_gouraud(gsGlobal,x,y,x+a,y+b,x-dx,y-dy,1,head,edge,edge);
    gsKit_prim_triangle_gouraud(gsGlobal,x,y,x-dx,y-dy,x-a,y-b,1,head,edge,edge);
    k *= .38f;
  }
}

static void creditMeteors(float time) {
  static const struct {float at, x, y, dx, dy;} paths[] = {
      {10.6f, 515, 37, -311, 114}, {15.4f, 91, 67, 207, 61},
      {21.7f, 405, 25, 181, 147}, {26.8f, 335, 26, -271, 164},
      {27.2f, 388, 31, -198, 119}
  };
  for (unsigned i = 0; i < sizeof(paths)/sizeof(paths[0]); i++) {
    float p = (time-paths[i].at)/1.53f;
    if (p <= 0 || p >= 1) continue;
    float x = paths[i].x+p*paths[i].dx, y = creditY(paths[i].y+p*paths[i].dy);
    int alpha = (int)(120*creditFade(p*4)*creditFade((1-p)*3));
    creditStreak(x,y,paths[i].dx*.32f,creditY(paths[i].dy*.32f),4,alpha);
    gsKit_prim_sprite(gsGlobal,x-1,y-1,x+1,y+1,1,GS_SETREG_RGBA(222,244,255,alpha));
  }
}

static void creditJourney(float time) {
  if (time >= 10 && time < 30) creditMeteors(time);
  if (time >= 30 && time < 50) creditCrystals(time-30);
}
