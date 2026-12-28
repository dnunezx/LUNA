// Memory Cards only. A shared indexed atlas holds the two molded faces and
// alternative label strips for virtual cards. The shell itself is live geometry.
#include "ui/texture_budget.h"
#include <malloc.h>
#include <zlib.h>

extern const unsigned char vmcShellData[];
extern const unsigned int vmcShellSize;
static GSTEXTURE vmcShell;
static int vmcShellFailed;

static int vmcCardBind(void) {
  if(vmcShellFailed)return 0;
  if(!vmcShell.Mem) {
    unsigned long bytes=512*256+1024,decoded=bytes;
    unsigned char *data=memalign(128,bytes);
    if(!data || uncompress(data,&decoded,vmcShellData,vmcShellSize)!=Z_OK || decoded!=bytes) {
      free(data);
      vmcShellFailed=1;
      return 0;
    }
    vmcShell=(GSTEXTURE){.Width=512,.Height=256,.PSM=GS_PSM_T8,
      .Mem=(u32 *)data,.Clut=(u32 *)(data+512*256),.ClutPSM=GS_PSM_CT32,
      .ClutStorageMode=GS_CLUT_STORAGE_CSM1,.Filter=GS_FILTER_LINEAR,.Delayed=GS_SETTING_ON};
  }
  return bindTextureSafe(gsGlobal,&vmcShell);
}

// Called after presentation, including the folder browser's standalone path.
static void vmcCardArtRelease(void *context) {
  (void)context;
  vmcShellFailed=0;
  if(!vmcShell.Mem)return;
  gsKit_TexManager_free(gsGlobal,&vmcShell);
  free(vmcShell.Mem);
  memset(&vmcShell,0,sizeof(vmcShell));
}

typedef struct {
  float cx,cy,height,sine,cosine;
  int alpha,grey,virt,textured;
} VmcCardView;

typedef struct {float x,y;} VmcCardPoint;

// Coordinates in face texels. Pitch the case back slightly to expose its
// lower lip, then rotate around the middle of its thickness.
static VmcCardPoint vmcCardProject(const VmcCardView *v,float x,float y,float z) {
  float depth=z*v->cosine-x*v->sine;
  y-=120;
  float scale=v->height/(248.0f-.30f*(depth*.984f+y*.178f));
  return (VmcCardPoint){v->cx+(x*v->cosine+z*v->sine)*scale,
                        v->cy+(y*.984f-depth*.178f)*scale};
}

static uint64_t vmcShellTone(const VmcCardView *v,float tone) {
  int c=(int)fminf(248,fmaxf(3,tone));
  return GS_SETREG_RGBA(c,c+1,c+5,v->alpha);
}

static void vmcShellQuad(VmcCardPoint a,VmcCardPoint b,VmcCardPoint c,VmcCardPoint d,
                         uint64_t front,uint64_t back) {
  gsKit_prim_triangle_gouraud(gsGlobal,a.x,a.y,b.x,b.y,c.x,c.y,2,front,front,back);
  gsKit_prim_triangle_gouraud(gsGlobal,a.x,a.y,c.x,c.y,d.x,d.y,2,front,back,back);
}

// Walk clockwise around the face. Only the outward wall can be seen.
// Two injection-molded halves meet in a narrow dark seam.
static void vmcShellWall(const VmcCardView *v,float x,float y,float x2,float y2,int lip) {
  VmcCardPoint a=vmcCardProject(v,x,y,16),b=vmcCardProject(v,x2,y2,16);
  VmcCardPoint c=vmcCardProject(v,x2,y2,-16),d=vmcCardProject(v,x,y,-16);
  if((b.x-a.x)*(d.y-a.y)-(b.y-a.y)*(d.x-a.x)>=0)return;
  float dx=x2-x,dy=y2-y;
  float light=(-dy*(.65f*v->cosine+.50f*v->sine)+.6f*dx)/sqrtf(dx*dx+dy*dy);
  float tone=(v->grey?122:35)+(v->grey?48:24)*light;
  VmcCardPoint e=vmcCardProject(v,x,y,1),f=vmcCardProject(v,x2,y2,1);
  VmcCardPoint g=vmcCardProject(v,x,y,-1.6f),h=vmcCardProject(v,x2,y2,-1.6f);
  uint64_t seam=vmcShellTone(v,tone*.32f);
  vmcShellQuad(a,b,f,e,vmcShellTone(v,tone+15),vmcShellTone(v,tone*.81f));
  vmcShellQuad(e,f,h,g,seam,seam);
  vmcShellQuad(g,h,c,d,vmcShellTone(v,lip?tone*.42f:tone+5),vmcShellTone(v,tone*.65f));
}

static uint64_t vmcFaceLight(const VmcCardView *v,float x,float y) {
  float spec=1-fabsf(x*.007f+y*.002f+.16f+v->sine*1.7f);
  spec=fmaxf(0,spec);
  int value=(int)(123-14*v->sine+(v->grey?13:36)*spec*spec);
  if(!v->textured)return vmcShellTone(v,value*(v->grey?1.25f:.31f));
  return GS_SETREG_RGBA(value,value,value,v->alpha);
}

typedef struct {VmcCardPoint p;float u,v;uint64_t light;} VmcShellVertex;

static VmcShellVertex vmcShellVertex(const VmcCardView *v,float x,float y,int alternate) {
  float u=fminf(191.5f,fmaxf(.5f,x+96));
  float t=fminf(239.5f,fmaxf(.5f,y));
  // Both VIRTUAL stickers occupy the same recess on their stock faces.
  float s=alternate?((v->grey?385:445)+t-132):(v->grey?u:192+u);
  return (VmcShellVertex){vmcCardProject(v,x,y,16),s,alternate?u:t,vmcFaceLight(v,x,y)};
}

static void vmcShellTriangle(VmcShellVertex a,VmcShellVertex b,VmcShellVertex c) {
  gsKit_prim_triangle_goraud_texture_3d(gsGlobal,&vmcShell,
      a.p.x,a.p.y,2,a.u,a.v,b.p.x,b.p.y,2,b.u,b.v,c.p.x,c.p.y,2,c.u,c.v,
      a.light,b.light,c.light);
}

static void vmcDrawCard(float cx,float cy,float height,int platform,int isVirtual,
                        float yaw,int alpha) {
  if(alpha<=0 || height<1)return;
  VmcCardView view={cx,cy,height,sinf(yaw),cosf(yaw),alpha>128?128:alpha,
                    platform==LUNA_VMC_PS1,isVirtual,vmcCardBind()};
  const VmcCardView *v=&view;
  // Cross sections follow the insertion key, four grip scallops and the
  // different bottom radii of the two shells. Keep label boundaries explicit.
  static const struct {unsigned char y,grey,black;} rows[]={
    {0,89,89},{1,93,93},{4,95,95},{7,96,96},
    {20,96,96},{24,93,93},{35,93,93},{39,96,96},
    {54,96,96},{80,96,96},{108,96,96},{128,96,96},
    {132,95,95},{136,93,93},{142,93,93},{146,96,96},
    {150,96,96},{155,93,93},{161,93,93},{165,96,96},
    {169,96,96},{174,93,93},{180,93,93},{184,96,96},
    {186,96,96},{188,96,96},{193,93,93},{199,93,93},{204,96,96},
    {208,96,96},{219,94,96},{228,89,96},{233,84,95},{237,77,93},
    {239,72,90},{240,64,85}
  };
  for(unsigned i=1;i<sizeof(rows)/sizeof(rows[0]);i++) {
    float y=rows[i-1].y,y2=rows[i].y;
    float r=v->grey?rows[i-1].grey:rows[i-1].black;
    float r2=v->grey?rows[i].grey:rows[i].black;
    vmcShellWall(v,r,y,r2,y2,0);
    vmcShellWall(v,-r2,y2,-r,y,0);
  }
  float end=v->grey?64:85;
  vmcShellWall(v,end,240,58,240,0);
  vmcShellWall(v,58,240,-58,240,1);
  vmcShellWall(v,-58,240,-end,240,0);

  const int label=132;
  for(unsigned i=1;i<sizeof(rows)/sizeof(rows[0]);i++) {
    float y=rows[i-1].y,y2=rows[i].y;
    float r=v->grey?rows[i-1].grey:rows[i-1].black;
    float r2=v->grey?rows[i].grey:rows[i].black;
    int alt=v->virt && y>=label && y2<=label+54;
    VmcShellVertex a=vmcShellVertex(v,-r,y,alt),b=vmcShellVertex(v,r,y,alt);
    VmcShellVertex c=vmcShellVertex(v,r2,y2,alt),d=vmcShellVertex(v,-r2,y2,alt);
    if(v->textured) {
      vmcShellTriangle(a,b,c);
      vmcShellTriangle(a,c,d);
    } else vmcShellQuad(a.p,b.p,c.p,d.p,a.light,d.light);
  }
}
