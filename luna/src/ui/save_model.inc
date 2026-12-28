// Native PS2 memory card icon renderer. Grid cells and the large preview
// share the same mesh, texture and animation clock.
#include "ui/texture_budget.h"
#include <malloc.h>

typedef struct {
  int count;
  float time[16], weight[16];
} SaveChannel;

typedef struct {
  GSTEXTURE texture;
  int16_t *mesh;
  int shapes, vertices;
  float center[3], scale, turnScale, period, speed;
  SaveChannel channel[8];
} SaveModel;

typedef struct {
  float x,y,u,v;
  int z;
  uint64_t color;
} SavePoint;

// Three visible rows plus two in flight when a held direction retargets.
enum { SAVE_MODEL_SLOTS = 15 };
static SaveModel saveModels[SAVE_MODEL_SLOTS];

static void saveModelRelease(int slot) {
  if((unsigned)slot>=SAVE_MODEL_SLOTS) return;
  SaveModel *m=&saveModels[slot];
  if(m->texture.Vram) gsKit_TexManager_free(gsGlobal,&m->texture);
  free(m->texture.Mem);
  free(m->mesh);
  memset(m,0,sizeof(*m));
}

static void saveModelFree(void) {
  for(int i=0;i<SAVE_MODEL_SLOTS;i++) saveModelRelease(i);
}

static unsigned modelWord(const unsigned char *p) {
  uint32_t v;
  memcpy(&v,p,4);
  return v;
}

static float modelFloat(const unsigned char *p) {
  float v;
  if((modelWord(p)&0x7f800000u)==0x7f800000u) return -1;
  memcpy(&v,p,4);
  return v;
}

static int modelSurface(GSTEXTURE *t,int width) {
  t->Width=t->Height=width;
  t->PSM=GS_PSM_CT32;
  t->Filter=GS_FILTER_LINEAR;
  t->Delayed=GS_SETTING_ON;
  t->Mem=memalign(128,width*width*4);
  return t->Mem!=NULL;
}

static int modelDecode(uint32_t *dst,const unsigned char *p,unsigned bytes,unsigned flags) {
  if(!(flags&4)) {
    for(int i=0;i<16384;i++) dst[i]=0x80ffffff;
    return 1;
  }
  if(flags&8) {
    if(bytes<4 || modelWord(p)>bytes-4) return 0;
    bytes=modelWord(p);
    p+=4;
  }
  for(int i=0;i<16384;) {
    int run=-16384;
    if(flags&8) {
      if(bytes<2) return 0;
      run=(int16_t)(p[0]|p[1]<<8);
      p+=2;
      bytes-=2;
    }
    int count=abs(run);
    unsigned used=run>0?2:count*2;
    if(!count || count>16384-i || bytes<used) return 0;
    for(int j=0;j<count;j++) {
      unsigned c=p[0]|p[1]<<8;
      // A1 is unused on many cards, even on entirely opaque textures.
      dst[i++]=0x80000000u | ((c&31)<<3) | ((c&992)<<6) | ((c&31744)<<9);
      if(run<0) p+=2;
    }
    if(run>0) p+=2;
    bytes-=used;
  }
  return 1;
}

static void modelWeights(const SaveModel *m,float seconds,float *w) {
  float frame=fmodf(seconds*60*m->speed,m->period),sum=0;
  for(int i=0;i<m->shapes;i++) {
    const SaveChannel *c=&m->channel[i];
    w[i]=0;
    if(!c->count) continue;
    int a=0;
    while(a+1<c->count && c->time[a+1]<=frame) a++;
    w[i]=c->weight[a];
    if(a+1<c->count && frame>c->time[a]) {
      float t=(frame-c->time[a])/(c->time[a+1]-c->time[a]);
      w[i]+=(c->weight[a+1]-w[i])*t;
    }
    sum+=w[i];
  }
  if(sum<0.0001f) {
    memset(w,0,8*sizeof(float));
    w[0]=1;
  } else for(int i=0;i<m->shapes;i++) w[i]/=sum;
}

typedef enum { MODEL_TILE, MODEL_PREVIEW } SaveModelView;

static void modelRender(SaveModel *m,float x,float y,float size,float height,float seconds,int alpha,
                        SaveModelView view,float phase,float light) {
  float weights[8];
  modelWeights(m,seconds,weights);
  // The mesh keeps the card's Z axis, opposite the browser's view space.
  // The transfer uses the preview's turn. Grid models play their own shape animation.
  float angle=view==MODEL_PREVIEW?-phase:0;
  float scale=view==MODEL_PREVIEW?m->turnScale:m->scale;
  float co=cosf(angle),si=sinf(angle);
  // The preview light turns twice as far as the mesh, so the relative
  // angle used to shade its normals is the negative of the model angle.
  float lightSi=view==MODEL_PREVIEW?-si:si;
  const int16_t *p=m->mesh;
  for(int i=0;i<m->vertices;i+=3) {
    SavePoint points[3];
    for(int j=0;j<3;j++) {
      SavePoint *q=&points[j];
      float px=0,py=0,pz=0;
      for(int s=0;s<m->shapes;s++,p+=4) {
        px+=weights[s]*p[0];
        py+=weights[s]*p[1];
        pz+=weights[s]*p[2];
      }
      px=(px-m->center[0])*scale;
      py=(py-m->center[1])*scale;
      pz=(pz-m->center[2])*scale;
      q->x=x+size*(co*px+si*pz);
      q->y=y+height*py;
      q->z=32768+(si*px-co*pz)*42000;
      q->u=p[4]*(1.f/32);
      q->v=p[5]*(1.f/32);
      // Keep the linear filter inside the icon even at the texture seam.
      q->u=fminf(127.5f,fmaxf(.5f,q->u));
      q->v=fminf(127.5f,fmaxf(.5f,q->v));
      float diffuse=(-0.35f*(co*p[0]+lightSi*p[2])-0.55f*p[1]+0.75f*(lightSi*p[0]-co*p[2]))/4096;
      float brightness=light*(0.63f+0.47f*fminf(1,fmaxf(0,diffuse)));
      const unsigned char *rgb=(const unsigned char *)(p+6);
      q->color=GS_SETREG_RGBA((int)fminf(255,rgb[0]*brightness),
                              (int)fminf(255,rgb[1]*brightness),
                              (int)fminf(255,rgb[2]*brightness),alpha);
      p+=8;
    }
    SavePoint *a=points,*b=points+1,*c=points+2;
    gsKit_prim_triangle_goraud_texture_3d(gsGlobal,&m->texture,
        a->x,a->y,a->z,a->u,a->v,b->x,b->y,b->z,b->u,b->v,
        c->x,c->y,c->z,c->u,c->v,a->color,b->color,c->color);
  }
}

static int saveModelLoad(int slot,const unsigned char *data,int len) {
  if((unsigned)slot>=SAVE_MODEL_SLOTS) return 0;
  saveModelRelease(slot);
  if(!data || len<40 || len>256*1024 || modelWord(data)!=0x10000) return 0;
  SaveModel *m=&saveModels[slot];
  unsigned shapes=modelWord(data+4),flags=modelWord(data+8),count=modelWord(data+16);
  if(!shapes || shapes>8 || flags>15 || !count || count>1800 || count%3) return 0;
  unsigned stride=shapes*8+16,bytes=count*stride;
  if(bytes+40>(unsigned)len) return 0;
  const unsigned char *p=data+20+bytes,*end=data+len;
  if(modelWord(p)!=1) return 0;
  m->vertices=count;
  m->shapes=shapes;
  m->period=modelWord(p+4);
  m->speed=modelFloat(p+8);
  unsigned channels=modelWord(p+16);
  if(m->period<1 || m->period>65536 || m->speed<0 || m->speed>16 || channels>shapes) return 0;
  p+=20;
  for(unsigned i=0;i<channels;i++) {
    if(end-p<8 || modelWord(p+4)>16) return 0;
    unsigned target=modelWord(p);
    // SLUS-21050 labels its only pose as 1. A static mesh is unambiguous.
    if(shapes==1 && target==1) target=0;
    if(target>=shapes) return 0;
    SaveChannel *c=&m->channel[target];
    if(c->count) return 0;
    c->count=modelWord(p+4);
    p+=8;
    if(end-p<c->count*8) return 0;
    for(int j=0;j<c->count;j++,p+=8) {
      // Some games put the wrap key one frame beyond the declared period.
      c->time[j]=modelFloat(p);
      c->weight[j]=modelFloat(p+4);
      if(c->time[j]<0 || c->time[j]>65537 || (j && c->time[j]<c->time[j-1]) ||
         c->weight[j]<0 || c->weight[j]>16) return 0;
    }
  }
  m->mesh=malloc(bytes);
  if(!m->mesh || !modelSurface(&m->texture,128) ||
     !modelDecode((uint32_t *)m->texture.Mem,p,end-p,flags)) {
    saveModelRelease(slot);
    return 0;
  }
  memcpy(m->mesh,data+20,bytes);
  int lo[3]={32767,32767,32767},hi[3]={-32768,-32768,-32768};
  for(unsigned i=0;i<count;i++) for(unsigned s=0;s<shapes;s++) for(int k=0;k<3;k++) {
    int v=m->mesh[i*(stride/2)+s*4+k];
    if(v<lo[k]) lo[k]=v;
    if(v>hi[k]) hi[k]=v;
  }
  float span=1;
  for(int k=0;k<3;k++) {
    m->center[k]=(hi[k]+lo[k])*0.5f;
    span=fmaxf(span,hi[k]-lo[k]);
  }
  m->scale=0.96f/fmaxf(span,(hi[0]-lo[0])+0.37f*(hi[2]-lo[2]));
  // Bound the swept cylinder once across all poses. A full turn then fits
  // at a constant scale even for models much deeper than they are wide.
  float radius2=0;
  for(unsigned i=0;i<count;i++) for(unsigned s=0;s<shapes;s++) {
    const int16_t *v=m->mesh+i*(stride/2)+s*4;
    float x=v[0]-m->center[0],z=v[2]-m->center[2];
    radius2=fmaxf(radius2,x*x+z*z);
  }
  m->turnScale=.96f/fmaxf(span,2*sqrtf(radius2));
  return 1;
}

static void saveModelPose(int slot,float cx,float cy,float size,float height,float seconds,float opacity,
                          SaveModelView view,float phase,float light) {
  if((unsigned)slot>=SAVE_MODEL_SLOTS || size<=0 || height<=0 || opacity<=0) return;
  int alpha=opacity>=1?128:(int)(opacity*128+.5f);
  if(!alpha)return;
  SaveModel *m=&saveModels[slot];
  if(!m->mesh || !bindTextureSafe(gsGlobal,&m->texture)) return;
  int aa=gsGlobal->PrimAAEnable;
  gsGlobal->PrimAAEnable=alpha==128?GS_SETTING_ON:GS_SETTING_OFF;
  gsKit_set_test(gsGlobal,GS_ZTEST_ON);
  modelRender(m,cx,cy,size,height,seconds,alpha,view,phase,light);
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
  gsGlobal->PrimAAEnable=aa;
}

static void saveModelTile(int slot,float cx,float cy,float size,float seconds,float opacity,float light) {
  saveModelPose(slot,cx,cy,size,size,seconds,opacity,MODEL_TILE,0,light);
}

static void saveModelPreview(int slot,float cx,float cy,float size,float seconds,float phase) {
  saveModelPose(slot,cx,cy,size,size,seconds,1,MODEL_PREVIEW,phase,1);
}

static void saveModelTransfer(int slot,float cx,float cy,float size,float seconds,
                              float phase,float yScale,float opacity) {
  saveModelPose(slot,cx,cy,size,size*yScale,seconds,opacity,MODEL_PREVIEW,phase,1);
}
