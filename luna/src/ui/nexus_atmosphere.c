/* Original LUNA renderer: Danny Nunez (dnunezx) 2026.
 * Scene architecture informed by the PSBBN-Nexus CommonBG research.
 * The separately supplied Sony PSBBN TIM2 artwork retains its ownership;
 * do not embed the artwork or the original signed controller in LUNA.
 */
#include "ui/nexus_atmosphere.h"
#include "ui/graphics.h"
#include "core_paths.h"
#include "common.h"
#include <dmaKit.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LAYER_W=1024, LAYER_H=512, LAYER_BYTES=LAYER_W*LAYER_H/2,
       CLUT_BYTES=64, CLOUD_SIZE=256, CLOUD_MAIN=50, CLOUD_SECONDARY=25,
       CLOUD_NOISE_COUNT=128 };
/* Logical 640x480 lens. The measured Nexus scene places the image planes at
 * 40 and 25 focal lengths and scales their 1024x512 geometry by the same
 * respective factors; both therefore have the same neutral projected size. */
static const float focal=500.0f;
typedef struct {
  float x,y,z,vx,vy,depthOpacity;
  uint64_t tint;
} Particle;
typedef struct { float pan,vertical,depth,yaw; } CameraPose;
typedef struct { float x,y,z,cosYaw,sinYaw; } BackgroundCamera;
typedef struct { float x,y,scale; } Projected;
static GSTEXTURE layers[2], cloud;
static Particle particles[CLOUD_MAIN+CLOUD_SECONDARY];
static float cloudNoise[CLOUD_NOISE_COUNT], noisePosition;
static float optionsPose, menuX, menuY, menuDepth;
static CameraPose cameraPose;
static int ready, clockValid;
static uint32_t lastMs, revealStart;

static float clamp(float x,float lo,float hi) { return fmaxf(lo,fminf(hi,x)); }
static float smooth(float t) { t=clamp(t,0,1);return t*t*(3-2*t); }
static uint32_t little32(const unsigned char *p) {
  return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static unsigned little16(const unsigned char *p) { return p[0]|(p[1]<<8); }

/* Accept only the bounded single-picture, linear 4-bit TIM2 format used by
 * the supplied original layers. Indexed pixels and original CLUT stay intact.
 */
static int loadLayer(GSTEXTURE *tex,const char *name) {
  char path[PATH_MAX+1];
  const char *root=lunaLauncherDirectory();
  if (!root || !*root) return -1;
  int length=snprintf(path,sizeof(path),"%sPSBBN-Nexus/%s",root,name);
  if(length<0 || (size_t)length>=sizeof(path))return -1;
  FILE *f=fopen(path,"rb");
  if(!f)return -1;
  unsigned char h[64];
  if(fread(h,1,sizeof(h),f)!=sizeof(h) || memcmp(h,"TIM2",4) ||
     h[4]!=4 || h[5]!=0 || little16(h+6)!=1 ||
     little32(h+16)!=48+LAYER_BYTES+CLUT_BYTES ||
     little32(h+20)!=CLUT_BYTES || little32(h+24)!=LAYER_BYTES ||
     little16(h+28)!=48 || little16(h+30)!=16 || h[33]!=1 ||
     h[34]!=3 || h[35]!=4 || little16(h+36)!=LAYER_W || little16(h+38)!=LAYER_H) {
    fclose(f);return -1;
  }
  /* DMAC reads aligned transfers; allow padding past the small 16-entry CLUT. */
  unsigned char *data=memalign(128,LAYER_BYTES+128);
  if(!data){fclose(f);return -1;}
  memset(data+LAYER_BYTES,0,128);
  int valid=fread(data,1,LAYER_BYTES+CLUT_BYTES,f)==LAYER_BYTES+CLUT_BYTES &&
            fgetc(f)==EOF && !ferror(f);
  fclose(f);
  if(!valid){free(data);return -1;}
  *tex=(GSTEXTURE){.Width=LAYER_W,.Height=LAYER_H,.PSM=GS_PSM_T4,
      .Mem=(u32*)data,.Clut=(u32*)(data+LAYER_BYTES),.ClutPSM=GS_PSM_CT32,
      .ClutStorageMode=GS_CLUT_STORAGE_CSM1,.Filter=GS_FILTER_LINEAR,.Delayed=GS_SETTING_ON};
  return 0;
}

/* The supplied stock cloud pattern is already RGBA8888 with GS-range alpha.
 * Keep all four channels and the full 256 x 256 resolution intact. */
static int loadCloud(void) {
  char path[PATH_MAX+1];
  int length=snprintf(path,sizeof(path),"%sPSBBN-Nexus/cloud_pattern_0000.raw",lunaLauncherDirectory());
  if(length<0 || (size_t)length>=sizeof(path))return -1;
  FILE *f=fopen(path,"rb");if(!f)return -1;
  const size_t bytes=CLOUD_SIZE*CLOUD_SIZE*4;
  u32 *pixels=memalign(128,bytes);
  if(!pixels){fclose(f);return -1;}
  int valid=fread(pixels,1,bytes,f)==bytes && fgetc(f)==EOF && !ferror(f);
  fclose(f);
  if(valid)for(size_t i=0;i<bytes/4;i++)if((pixels[i]>>24)>128){valid=0;break;}
  if(!valid){free(pixels);return -1;}
  cloud=(GSTEXTURE){.Width=CLOUD_SIZE,.Height=CLOUD_SIZE,.PSM=GS_PSM_CT32,
      .Mem=pixels,.Filter=GS_FILTER_LINEAR,.Delayed=GS_SETTING_ON};
  return 0;
}

static float randomUnit(uint32_t *state) {
  *state=*state*1664525U+1013904223U;
  return (*state>>8)*(1.0f/16777216.0f);
}
static void seedParticles(void) {
  uint32_t seed=0x4e455855U;
  for(int i=0;i<CLOUD_NOISE_COUNT;i++)cloudNoise[i]=.18f+.82f*randomUnit(&seed);
  noisePosition=0;
  for(int i=0;i<CLOUD_MAIN+CLOUD_SECONDARY;i++) {
    Particle *p=&particles[i];
    p->x=randomUnit(&seed)*3-1.5f;
    p->y=randomUnit(&seed)-.5f;
    int near=i>=CLOUD_MAIN;
    // Split the volume into distant blue haze and nearer, faster wisps.
    float depth=(randomUnit(&seed)+(near?0:1))*.5f;
    p->z=2500+depth*15000;
    p->depthOpacity=1-4*(depth-.5f)*(depth-.5f);
    float speed=near?.024f:.012f;
    p->vx=(randomUnit(&seed)-.5f)*speed;
    p->vy=(randomUnit(&seed)-.5f)*speed;
    p->tint=near?GS_SETREG_RGBA(78,104,128,0):
        GS_SETREG_RGBA(24+(i%5)*4,42+(i%7)*4,118,0);
  }
  // Composite the alpha-blended wisps back to front. Their world depth is
  // fixed, so the ordering only needs to be computed during setup.
  for(int i=CLOUD_MAIN+1;i<CLOUD_MAIN+CLOUD_SECONDARY;i++) {
    Particle p=particles[i];
    int j=i;
    while(j>CLOUD_MAIN && particles[j-1].z<p.z) {
      particles[j]=particles[j-1];
      j--;
    }
    particles[j]=p;
  }
}
static void freeTexture(GSTEXTURE *tex) {
  if(!tex->Mem)return;
  if(gsGlobal)gsKit_TexManager_free(gsGlobal,tex);
  free(tex->Mem);
  memset(tex,0,sizeof(*tex));
}
void uiNexusAtmosphereRelease(void) {
  if(gsGlobal && (layers[0].Mem || layers[1].Mem || cloud.Mem)) {
    gsKit_queue_exec(gsGlobal);gsKit_finish();dmaKit_wait_fast();
  }
  freeTexture(&layers[0]);freeTexture(&layers[1]);freeTexture(&cloud);
  ready=clockValid=0;
  optionsPose=menuX=menuY=menuDepth=0;
  cameraPose=(CameraPose){0};
}
int uiNexusAtmospherePrepare(void) {
  if(ready)return 0;
  if(!gsGlobal || loadLayer(&layers[0],"space_layer1.tm2") ||
     loadLayer(&layers[1],"space_layer3.tm2") || loadCloud()) {
    uiNexusAtmosphereRelease();return -1;
  }
  seedParticles();ready=1;return 0;
}
int uiNexusAtmosphereActive(void) { return ready; }

void uiNexusAtmosphereOptions(float progress) {
  if(ready)optionsPose=clamp(progress,0,1);
}
void uiNexusAtmosphereMenu(float x,float y,float depth) {
  if(!ready)return;
  menuX=clamp(x,-.14f,.14f);menuY=clamp(y,-.10f,.10f);
  menuDepth=clamp(depth,-.2f,.2f);
}

static float follow(float current,float target,float retain) {
  float offset=current-target;
  if(fabsf(offset)<.00005f)return target;
  return target+offset*retain;
}

static BackgroundCamera updateCamera(uint32_t elapsed) {
  CameraPose target={menuX-optionsPose*.09f,menuY,menuDepth,
                     menuX*.45f-optionsPose*.035f};
  if(!clockValid || elapsed>250) {
    cameraPose=target;
  } else if(elapsed && (cameraPose.pan!=target.pan || cameraPose.vertical!=target.vertical ||
                         cameraPose.depth!=target.depth || cameraPose.yaw!=target.yaw)) {
    // An elapsed-time response gives the background a short lag and lets it
    // settle across scene boundaries and direction changes.
    float retain=expf(-(float)elapsed/110.0f);
    cameraPose.pan=follow(cameraPose.pan,target.pan,retain);
    cameraPose.vertical=follow(cameraPose.vertical,target.vertical,retain);
    cameraPose.depth=follow(cameraPose.depth,target.depth,retain);
    cameraPose.yaw=follow(cameraPose.yaw,target.yaw,retain);
  }
  const float yaw=cameraPose.yaw;
  return (BackgroundCamera){-cameraPose.pan*640*25,cameraPose.vertical*480*25,
      cameraPose.depth*3000,yaw?cosf(yaw):1,yaw?sinf(yaw):0};
}

/* Perspective projection of the independent background camera. The GS
 * viewport scales the logical canvas rather than changing world geometry. */
static Projected project(BackgroundCamera camera,float x,float y,float z) {
  x-=camera.x;y-=camera.y;z-=camera.z;
  float lateral=x*camera.cosYaw-z*camera.sinYaw;
  float depth=x*camera.sinYaw+z*camera.cosYaw;
  if(depth<=100)return (Projected){0};
  float scale=focal/depth;
  return (Projected){(.5f+lateral*scale/640.0f)*gsGlobal->Width,
      (.5f-y*scale/480.0f)*gsGlobal->Height,scale};
}
static void plane(GSTEXTURE *tex,BackgroundCamera camera,float distance,int rotate,float alpha) {
  int opacity=(int)(128*alpha);
  if(!opacity)return;
  if(!bindTextureSafe(gsGlobal,tex))return;
  // Two projected edges suffice. Each edge has the same depth at top and
  // bottom because the wallpaper camera only translates and yaws.
  const float x=LAYER_W*.5f*distance,y=LAYER_H*.5f*distance,z=focal*distance;
  Projected left=project(camera,-x,y,z),right=project(camera,x,y,z);
  float height=(2*y/480.0f)*gsGlobal->Height;
  float ul=rotate?LAYER_W-1:0,ur=rotate?0:LAYER_W-1;
  float vt=rotate?LAYER_H-1:0,vb=rotate?0:LAYER_H-1;
  uint64_t color=GS_SETREG_RGBA(128,128,128,opacity);
  gsKit_prim_quad_texture(gsGlobal,tex,
      left.x,left.y,ul,vt,right.x,right.y,ur,vt,
      left.x,left.y+height*left.scale,ul,vb,right.x,right.y+height*right.scale,ur,vb,0,color);
}
/* New, deterministic shared noise field instead of the original precomputed
 * table/code. Clouds drift through a coherent field rather than twinkle
 * independently. The two sprite groups share the texture and scene pose. */
static float cloudLight(float x) {
  float position=(x+1.5f)*(CLOUD_NOISE_COUNT/3.0f)+noisePosition;
  int index=(int)position;
  float t=smooth(position-index);
  float a=cloudNoise[index&(CLOUD_NOISE_COUNT-1)];
  float b=cloudNoise[(index+1)&(CLOUD_NOISE_COUNT-1)];
  return a+(b-a)*t;
}
static void cloudPass(float dt,BackgroundCamera camera,float reveal,int first,int end,int near) {
  float w=gsGlobal->Width,h=gsGlobal->Height;
  const float halfWidth=(near?2900:4300)*w/640;
  const float halfHeight=(near?2450:3550)*h/480;
  const float maxAlpha=(near?27:112)*reveal;
  for(int i=first;i<end;i++) {
    Particle *p=&particles[i];
    p->x+=p->vx*dt;p->y+=p->vy*dt;
    if(p->x>1.5f)p->x-=3;else if(p->x<-1.5f)p->x+=3;
    if(p->y>.5f)p->y-=1;else if(p->y<-.5f)p->y+=1;
    if(maxAlpha<1)continue;
    Projected p2=project(camera,p->x*15000,p->y*15000,p->z);
    if(!p2.scale)continue;
    float x=p2.x,y=p2.y;
    float rx=halfWidth*p2.scale,ry=halfHeight*p2.scale;
    float left=x-rx,right=x+rx,top=y-ry,bottom=y+ry;
    if(right<=0 || bottom<=0 || left>=w || top>=h)continue;
    float opacity=maxAlpha*(1-4*p->y*p->y)*p->depthOpacity;
    if(opacity<1)continue;
    int alpha=(int)(opacity*cloudLight(p->x));
    if(!alpha)continue;
    /* Very close billboards can exceed the GS coordinate range. Clip their
     * screen rectangle, preserving the source sampling coordinates. */
    float u1=0,u2=CLOUD_SIZE-1,v1=0,v2=CLOUD_SIZE-1;
    if(left<0 || right>w) {
      float texelsPerPixel=(CLOUD_SIZE-1)/(2*rx);
      if(left<0){u1=-left*texelsPerPixel;left=0;}
      if(right>w){u2-=(right-w)*texelsPerPixel;right=w;}
    }
    if(top<0 || bottom>h) {
      float texelsPerPixel=(CLOUD_SIZE-1)/(2*ry);
      if(top<0){v1=-top*texelsPerPixel;top=0;}
      if(bottom>h){v2-=(bottom-h)*texelsPerPixel;bottom=h;}
    }
    gsKit_prim_sprite_texture(gsGlobal,&cloud,left,top,u1,v1,right,bottom,u2,v2,
        0,p->tint|GS_SETREG_RGBA(0,0,0,alpha));
  }
}

int uiNexusAtmosphereDraw(uint32_t now) {
  if(!ready)return 0;
  if(!clockValid)revealStart=now;
  uint32_t elapsed=now-lastMs;
  float dt=clockValid && elapsed<=250 ? elapsed*.001f:0;
  // Game and menu focus changes leave the target at rest. Only transitions
  // supply a camera pose. Cloud animation uses its own clock.
  BackgroundCamera camera=updateCamera(elapsed);
  lastMs=now;clockValid=1;
  float reveal=smooth((now-revealStart)/2000.0f);
  noisePosition+=dt*CLOUD_NOISE_COUNT/3600.0f;
  if(noisePosition>=CLOUD_NOISE_COUNT)noisePosition-=CLOUD_NOISE_COUNT;
  GSTEST savedTest=*gsGlobal->Test;
  uint64_t savedBlend=gsGlobal->PrimAlpha;
  int savedAlpha=gsGlobal->PrimAlphaEnable,savedPabe=gsGlobal->PABE;
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
  gsKit_set_test(gsGlobal,GS_ATEST_OFF);
  gsGlobal->PrimAlphaEnable=GS_SETTING_OFF;
  // One untextured gradient replaces the black clear underneath the layers.
  uint64_t top=GS_SETREG_RGBA((int)reveal,(int)(2*reveal),(int)(5*reveal),128);
  uint64_t bottom=GS_SETREG_RGBA((int)(3*reveal),(int)(6*reveal),(int)(14*reveal),128);
  gsKit_prim_quad_gouraud(gsGlobal,0,0,gsGlobal->Width,0,0,gsGlobal->Height,
      gsGlobal->Width,gsGlobal->Height,0,top,top,bottom,bottom);
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal,GS_SETREG_ALPHA(0,2,0,1,0),0);
  // The nearer star plane fades first in Game Options. Clouds keep their
  // opacity and continue drifting at the same rate.
  plane(&layers[0],camera,40,1,.8f*(1-smooth(optionsPose))*reveal);
  plane(&layers[1],camera,25,0,(1-smooth(optionsPose/.72f))*reveal);
  int showClouds=reveal>=1.0f/112 && bindTextureSafe(gsGlobal,&cloud);
  if(showClouds) {
    cloudPass(dt,camera,reveal,0,CLOUD_MAIN,0);
    gsKit_set_primalpha(gsGlobal,GS_SETREG_ALPHA(0,1,0,1,0),0);
    cloudPass(dt,camera,reveal,CLOUD_MAIN,CLOUD_MAIN+CLOUD_SECONDARY,1);
  } else {
    // Keep positions advancing during the reveal or a failed texture bind.
    cloudPass(dt,camera,0,0,CLOUD_MAIN+CLOUD_SECONDARY,0);
  }
  gsGlobal->PrimAlphaEnable=savedAlpha;
  gsKit_set_primalpha(gsGlobal,savedBlend,savedPabe);
  *gsGlobal->Test=savedTest;
  gsKit_set_test(gsGlobal,savedTest.ATE?GS_ATEST_ON:GS_ATEST_OFF);
  return 1;
}
