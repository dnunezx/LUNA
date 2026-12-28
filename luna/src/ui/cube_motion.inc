#define CUBE_ROAM_TOP 20.0f
#define CUBE_ROAM_BOTTOM 378.0f

static float cubeMotionSide(const CubeMenu *m) {
  if(cubeMenuStyle.motion==LUNA_CUBE_MOTION_ORIGINAL)return m->cubeSide;
  // Wave shares the 25-unit size from Nexus top_list 0x9a24.
  return (cubeMenuStyle.motion==LUNA_CUBE_MOTION_NEXUS ||
          cubeMenuStyle.motion==LUNA_CUBE_MOTION_WAVE)?25.0f:31.0f;
}

/* Nexus top_list 0xbf54 and 0xca48. Position and rotation share one
 * timer per object. Angles are in degrees before SetRot. */
typedef struct {
  float x,z,amplitude,angle,rate;
  CubeVec start,spin;
} NexusPath;
static const NexusPath nexusPaths[10]={
  {    0,   1,-1.5f,30,  .1f,{ 0, 0, 0},{ .05f,-.15f,  .1f}},
  { 1.2f,   4,    1,60,  .2f,{ 0, 0,45},{ .05f, -.1f,  .1f}},
  {    2,  -5,-2.5f,90, -.1f,{45, 0, 0},{ -.1f, .15f,  .1f}},
  {-1.8f,4.5f,   -1,30,-.08f,{ 0,45, 0},{  .1f, .15f,-.05f}},
  { 2.5f,3.5f,   -2, 0,  .1f,{30, 0, 0},{  .1f,-.05f,  .1f}},
  {    0,1.5f,-2.5f,30,  .1f,{ 0, 0, 0},{  .1f, .14f, .05f}},
  {-2.5f,  -4,    3,60,  .2f,{ 0, 0, 0},{ .12f, .15f,  .1f}},
  { 1.5f,1.5f,    1,90, -.1f,{ 0,45,45},{  .1f,  .1f,  .1f}},
  {-1.5f,   5,-1.5f,30,-.08f,{45, 0, 0},{ -.1f, .15f,  .1f}},
  { 5.5f,  -2,   -2,90,  .1f,{ 0,45, 0},{  .1f, .15f,-.05f}}
};
static const NexusPath *cubeNexusPath(const CubeMenu *m,int row,float *t) {
  int slot=row%NEXUS_TIMER_COUNT;
  // 0xb5d0..0xb658: normalized 1,000,000 ms linear timer times 36,000.
  *t=m->phase[slot]*36;
  return &nexusPaths[(m->nexusOffset+slot)%10];
}
static CubeVec cubeNexusRotation(const CubeMenu *m,int row) {
  float t;
  const NexusPath *p=cubeNexusPath(m,row,&t);
  // Disp2D faces the camera, reversing the local X and Z axes in LUNA.
  return (CubeVec){-(p->start.x+p->spin.x*t)*CUBE_PI/180,
                   (p->start.y+p->spin.y*t)*CUBE_PI/180,
                   -(p->start.z+p->spin.z*t)*CUBE_PI/180};
}
static CubeVec cubeNexusPosition(const CubeMenu *m,int row,float scroll) {
  // 0xbc80: menus with 1..3 items share a layout, as do all with 8+.
  static const struct {float x,y,z,scale;} layouts[]={
    {195,5,230,15},{195,-5,220,18},{195,-15,205,20.5f},
    {200,-15,185,22.5f},{202.5f,-15,170,24},{205,-15,150,25}
  };
  int n=m->totalRows<3?0:m->totalRows>8?5:m->totalRows-3;
  float t;
  const NexusPath *p=cubeNexusPath(m,row,&t);
  float scale=layouts[n].scale;
  float dz=scale*(p->z+p->amplitude*cubeSin(p->angle+p->rate*t));
  /* top_list 0xe84, 0x113c and 0x13a4: a titled, left-aligned list
   * reserves 4..7 row intervals and a title band on the 640x480 screen.
   * Keep the full depth for cubeProject's 500-unit focal distance. */
  int intervals=m->totalRows<=5?4:m->totalRows>=8?7:m->totalRows-1;
  float pitch=.0583f*480;
  float originY=(.5f+.0875f*.5f)*480-intervals*pitch*.5f;
  float x=.275f*640+layouts[n].x+p->x*scale;
  float y=originY+layouts[n].y+(row-scroll)*pitch;
  return (CubeVec){320-x,240-y,-(layouts[n].z+dz)};
}

static CubeVec cubePosition(int i,float seconds) {
  float t=seconds*30,x=0,y=0,z=0;
  /* Seven independent PSBBN-derived paths, spaced for larger LUNA crystals. */
  switch(i) {
    case 0:x=5.8f;y=3;z=-5.4f+1.5f*cubeSin(30+.1f*t);break;
    case 1:x=4+cubeSin(135+.2f*t);y=5;z=6.5f+cubeSin(60+.2f*t);break;
    case 2:x=3+cubeSin(-.1f*t);y=1.8f;z=2+cubeSin(90-.1f*t);break;
    case 3:x=11+2*cubeSin(.1f*t-130);y=.3f;z=18+2*cubeSin(30-.08f*t);break;
    case 4:x=4+cubeSin(.1f*t);y=-5.5f;z=13+3*cubeSin(.1f*t+90);break;
    case 5:x=9+1.2f*cubeSin(.1f*t+180);y=-5.7f-.6f*cubeSin(-.1f*t-30);z=6+3*cubeSin(.1f*t+270);break;
    case 6:x=3.5f+cubeSin(.08f*t);y=-2.2f+.5f*cubeSin(.1f*t);z=-3+cubeSin(.07f*t);break;
  }
  return (CubeVec){-25*x,25*y,25*z};
}
static CubeVec cubeOriginalPosition(const CubeMenu *m,int row,float scroll) {
  CubeVec p=cubePosition(row%CUBE_PATH_COUNT,m->phase[row%CUBE_SCENE_CAPACITY]);
  if(m->cubeStep>0) {
    float depthScale=(500+p.z)/500;
    float center=m->cubeTop+(row-scroll)*m->cubeStep+m->listLine*.5f;
    p.x-=m->contentOffsetX*depthScale;
    p.y=(240-center)*depthScale;
  }
  return p;
}

static CubeVec cubeFormationRotation(const CubeMenu *m,int row) {
  if(cubeMenuStyle.motion==LUNA_CUBE_MOTION_NEXUS)return cubeNexusRotation(m,row);
  int i=row%CUBE_SCENE_CAPACITY;
  float seconds=m->time;
  if(cubeMenuStyle.motion==LUNA_CUBE_MOTION_LUNAR_ORBIT) {
    int slot=row%CUBE_DRAW_CAPACITY;
    if(m->lightRow[slot]==row)seconds+=m->lunarSpin[slot];
  }
  float t=seconds*(1.10f*6.63f/16.54f);
  return (CubeVec){.42f+i*.53f+t*(.11f+.019f*i),
      .65f+i*.81f+t*((i&1)?-.23f:.17f),i*.39f+t*(.08f+.015f*i)};
}

// Carry the current attraction through repeat input, independently of label timing.
static float cubeAttraction(const CubeMenu *m,int row,float progress) {
  int slot=row-m->magnetFirst;
  float from=slot>=0 && slot<CUBE_MAGNET_CAPACITY?m->magnetFrom[row%CUBE_MAGNET_CAPACITY]:0;
  return from+((row==m->selected)-from)*progress;
}

// Close the selected cube's gap equally from both sides of the ring.
static float cubeMagnetOffset(int row,int selected,int count) {
  if(count<3)return 0;
  int distance=(row-selected)%count;
  if(!distance)return 0;
  if(distance<0)distance+=count;
  return CUBE_PI*(2*distance-count)/(count*(count-1));
}

static CubeVec cubeFormationPosition(const CubeMenu *m,int row,float scroll,int settled) {
  if(cubeMenuStyle.motion==LUNA_CUBE_MOTION_ORIGINAL)return cubeOriginalPosition(m,row,scroll);
  if(cubeMenuStyle.motion==LUNA_CUBE_MOTION_NEXUS)return cubeNexusPosition(m,row,scroll);
  float slot=row-scroll;
  float phase=2*CUBE_PI*slot/m->itemCount;
  float x=0,y=0,z=0;
  // Rates in radians per second, calibrated after projection for each path.
  switch(cubeMenuStyle.motion) {
    case LUNA_CUBE_MOTION_LUNAR_ORBIT: {
      // One turn per minute. Bank the ellipse around the right column's midpoint.
      float a=phase+.35f+m->time*(2*CUBE_PI/60);
      float c=cosf(a),s=sinf(a);
      float u=94*c,v=m->orbitRadiusY*s;
      x=150+.96f*u+.28f*v;
      y=-.28f*u+.96f*v;
      z=-170-14*c+103*s;
      break;
    }
    case LUNA_CUBE_MOTION_WAVE: {
      // One continuous helix. Each row follows the preceding cube around the axis.
      float halfRows=(m->itemCount-1)*.5f,level=slot-halfRows;
      float angle=2.78f+1.12f*level-m->time*(2*CUBE_PI/14);
      float front=cosf(angle);
      z=-170-68*front;
      // Fading rows keep turning at the ends of the centered column.
      float pitch=fminf(57,m->waveSpan/fmaxf(1,2*halfRows));
      float rowY=240+pitch*fminf(halfRows,fmaxf(-halfRows,level))+5*front;
      float depthScale=(500+z)/500;
      return (CubeVec){-150*depthScale-58*sinf(angle),(240-rowY)*depthScale,z};
    }
    case LUNA_CUBE_MOTION_MAGNETIC: {
      float inset=(m->roamTop-CUBE_ROAM_TOP)/(144-CUBE_ROAM_TOP);
      float u=settled?1:cubeSmooth(m->magnetProgress);
      float weight=cubeAttraction(m,row,u);
      float offset=u*cubeMagnetOffset(row,m->selected,m->itemCount);
      // Blend from the same attraction weights when a press interrupts a transfer.
      if(u<1)for(int i=0;i<CUBE_MAGNET_CAPACITY;i++) {
        int previous=m->magnetFirst+i;
        float from=m->magnetFrom[previous%CUBE_MAGNET_CAPACITY];
        if(from>0)offset+=(1-u)*from*cubeMagnetOffset(row,previous,m->itemCount);
      }
      float t=m->time*(.037f+.002f*inset),sway=sinf(t);
      float bend=phase+offset+1.15f+t+.38f*weight;
      float radius=1-weight;
      // Keep the ring centered in the right column as the crystals move in depth.
      // The short layout reserves the title band above Game Options.
      float centerY=(m->roamTop+CUBE_ROAM_BOTTOM)*.5f;
      x=150+6*sway*weight+radius*106*cosf(bend);
      y=240-centerY+4*sway*weight+radius*(118-49*inset)*sinf(bend);
      z=-170+radius*48*sinf(bend+.38f)-(108+9*sway)*weight;
      break;
    }
  }
  // Project the ring about a fixed center as the cubes move in depth.
  float depthScale=(500+z)/500;
  return (CubeVec){-x*depthScale,y*depthScale,z};
}
