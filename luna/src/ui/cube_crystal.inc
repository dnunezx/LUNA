/* ROCKet System Configuration glass, adapted to LUNA's GS context and
 * projected menu mesh. The console supplies both maps via rom0:TEXIMAGE. */
typedef struct {
  float x,y,q,u,v,ru,rv;
} CubeCrystalVertex;
typedef struct {
  CubeCrystalVertex v[4];
  u64 tint,flat;
  int aa;
} CubeCrystalFace;
static GSTEXTURE *crystalBump,*crystalReflection;
static u32 crystalScratch;
static int crystalReady,crystalHub;

static u64 crystalColor(CubeVec tint,float amount,float glint) {
  return cubeColor(fminf(255,tint.x*amount+glint),fminf(255,tint.y*amount+glint),
                   fminf(255,tint.z*amount+glint),1);
}

/* Use the same projected vertices as the existing joined outline. Scale
 * field-space displacements to the current cube and framebuffer instead
 * of assuming OSDSYS's fixed 640x224 field and XYOFFSET. */
static void crystalBuild(CubeCrystalFace *faces,const CubeGlass *s,CubeVec camera) {
  CubePoint center=cubeProject(s->position,camera);
  CubePoint corners[8];
  cubeGlassProjectCorners(s,camera,corners);
  CubeVec tint=cubeStyleTint(s->style);
  float focus=s->highlight;
  if(s->style->color==LUNA_CUBE_COLOR_ORIGINAL)
    tint=(CubeVec){1-focus,1+.5f*focus,1+focus};
  else {
    float light=1+.36f*focus;
    tint=(CubeVec){light*tint.x,light*tint.y,light*tint.z};
  }
  for(int f=0;f<6;f++) {
    CubeCrystalFace *face=&faces[f];
    CubeVec n=s->face[f].normal;
    n.x=-n.x;n.y=-n.y;
    for(int j=0;j<4;j++) {
      CubePoint p=corners[cubeUnitCorner[f][j]];
      CubeCrystalVertex *v=&face->v[j];
      float x=(p.x-320)/500,y=(p.y-240)/500;
      float inv=1/sqrtf(1+x*x+y*y);
      float dot=(n.x*x+n.y*y+n.z)*inv;
      v->q=1/fmaxf(16,p.depth);
      v->x=(p.x-s->left)*cubeWork[0].Width/s->width;
      v->y=(p.y-s->top)*cubeWork[0].Height/s->height;
      float displacement=.37f*s->side*500*v->q;
      v->u=320+.95f*(p.x-320)+.0175f*(center.x-320)-displacement*n.x;
      v->v=240+.95f*(p.y-240)+.0175f*(center.y-240)-displacement*n.y;
      v->ru=(1+x*inv+2*fabsf(dot)*n.x)*.5f;
      v->rv=(1+y*inv+2*fabsf(dot)*n.y)*.25f;
      if(j==0) {
        float fres=1-cubeClamp(fabsf(dot)),square=fres*fres;
        float glint=2000*square*square;
        if(fres>.90f)glint*=.5f-.5f*cosf((1-fres)*10*CUBE_PI);
        face->aa=fres<=.99f;
        face->tint=crystalColor(tint,100,glint);
        face->flat=crystalColor(tint,100*square,0);
      }
    }
  }
}

static void crystalDepth(int test) {
  u64 *p=cubePacket(2);
  u32 depth=crystalScratch+cubeWork[0].Width*cubeWork[0].Height*4;
  p[0]=GS_SETREG_ZBUF(depth/8192,GS_PSMZ_16S&15,0);
  p[1]=gsGlobal->PrimContext?GS_ZBUF_2:GS_ZBUF_1;
  p[2]=GS_SETREG_TEST(0,0,0,0,0,0,1,test);
  p[3]=gsGlobal->PrimContext?GS_TEST_2:GS_TEST_1;
}

enum CrystalPass { CRYSTAL_REFRACT,CRYSTAL_EMBOSS,CRYSTAL_FLAT,CRYSTAL_MASK,CRYSTAL_REFLECT };
static void crystalFaces(const CubeCrystalFace *faces,int front,enum CrystalPass pass,float shift) {
  static const float tile[6][2]={{0,0},{.5f,0},{.5f,.5f},{0,.5f},{.25f,0},{0,.25f}};
  const CubeGlass *s=cubeRenderScene;
  int textured=pass!=CRYSTAL_FLAT && pass!=CRYSTAL_MASK;
  int emboss=pass==CRYSTAL_EMBOSS;
  // The front glass reuses the flat layer's depth buffer without clearing it.
  // Use the next depth for both the front glass and its two emboss draws.
  int z=crystalHub && front && (pass==CRYSTAL_REFRACT || emboss) ? 0xf011 : 0xf010;
  int frosted=s->style->finish==LUNA_CUBE_FINISH_FROSTED;
  for(int f=0;f<6;f++) {
    if(((s->visible>>f)&1)!=front)continue;
    const CubeCrystalFace *face=&faces[f];
    int aa=!emboss && (pass!=CRYSTAL_REFRACT || face->aa);
    u64 color=0;
    switch(pass) {
      case CRYSTAL_REFRACT:
        color=face->tint;
        if(front && frosted)color=cubeColor((color&255)*.66f,((color>>8)&255)*.66f,
                                           ((color>>16)&255)*.66f,1);
        break;
      case CRYSTAL_EMBOSS:color=cubeColor(8,8,8,1);break;
      case CRYSTAL_FLAT:color=face->flat;break;
      case CRYSTAL_MASK:color=cubeColor(0,0,0,1);break;
      case CRYSTAL_REFLECT:color=crystalColor(cubeStyleTint(s->style),frosted?165:120,0);break;
    }
    u64 *p=cubePacket(1+4*(textured?3:2));
    *p++=4|(textured<<4)|((emboss||!textured)<<6)|(aa<<7)|(gsGlobal->PrimContext<<9);
    *p++=GS_PRIM;
    for(int j=0;j<4;j++) {
      const CubeCrystalVertex *v=&face->v[j];
      float q=emboss?v->q:1;
      if(textured) {
        float u,t;
        if(emboss) {
          const float *uv=cubeUnitMesh[f][j]+6;
          u=(uv[0]+tile[f][0]+shift)*q;
          t=(uv[1]+tile[f][1]+shift)*q;
        } else if(pass==CRYSTAL_REFLECT) {
          u=v->ru;t=v->rv;
        } else {
          u=front?(v->u-s->left)/s->width:v->u/640;
          t=front?(v->v-s->top)/s->height:v->v/480;
        }
        *p++=(u64)cubeFloatBits(u*cubeTextureScaleX)|((u64)cubeFloatBits(t*cubeTextureScaleY)<<32);
        *p++=GS_ST;
      }
      *p++=(color&0xffffffffULL)|((u64)cubeFloatBits(q)<<32);*p++=GS_RGBAQ;
      *p++=GS_SETREG_XYZ2(gsKit_float_to_int_x(gsGlobal,v->x),
                          gsKit_float_to_int_y(gsGlobal,v->y),z);
      *p++=GS_XYZ2;
    }
  }
}

static void crystalEmboss(const CubeCrystalFace *faces,int front) {
  cubeBind(crystalBump,0,1);
  crystalDepth(2);
  cubeBlend(2);crystalFaces(faces,front,CRYSTAL_EMBOSS,.01f);
  cubeBlend(3);crystalFaces(faces,front,CRYSTAL_EMBOSS,0);
}

static void crystalRender(const CubeGlass *s,CubeVec camera) {
  CubeCrystalFace faces[6];
  cubeRenderScene=s;
  crystalBuild(faces,s,camera);
  // A fully covered pixel owns the shared diagonal in each AA1 layer.
  // Clear depth with ALWAYS before switching the face draws to GREATER.
  cubeTarget(0);crystalDepth(1);cubeClearWork();
  if(crystalHub)crystalDepth(3);
  cubeBind(&cubeScreen,0,0);
  cubeBlend(1);crystalFaces(faces,0,CRYSTAL_REFRACT,0);
  crystalEmboss(faces,0);

  cubeTarget(1);crystalDepth(1);cubeClearWork();
  if(crystalHub)crystalDepth(3);
  cubeBlend(1);crystalFaces(faces,0,CRYSTAL_FLAT,0);
  crystalDepth(3);cubeBlend(2);crystalFaces(faces,1,CRYSTAL_MASK,0);
  cubeTarget(0);cubeBlit(&cubeWork[1],0,0,1,1,1,2);

  cubeTarget(1);crystalDepth(crystalHub?3:1);
  cubeBind(&cubeWork[0],0,0);
  cubeBlend(1);crystalFaces(faces,1,CRYSTAL_REFRACT,0);
  crystalEmboss(faces,1);

  cubeTarget(0);crystalDepth(1);cubeClearWork();
  if(crystalHub)crystalDepth(3);
  cubeBind(crystalReflection,0,1);
  cubeBlend(1);crystalFaces(faces,1,CRYSTAL_REFLECT,0);
  crystalDepth(3);cubeBlend(2);crystalFaces(faces,1,CRYSTAL_MASK,0);
  cubeTarget(1);cubeBlit(&cubeWork[0],0,0,1,1,1,2);
}

/* Finish each layer on screen before the next crystal samples it. The
 * target switch and texture bind flush the GS texture cache, so all
 * layers can reuse the same half-size work tiles and local depth buffer. */
static void crystalComposite(const CubeGlass *s,CubeVec camera) {
  if(s->fade<=0)return;
  crystalRender(s,camera);
  cubeTarget(-1);
  cubeBlit(&cubeWork[1],0,0,1,1,s->fade,1);
}

static int crystalDrawScene(CubeGlass *scene,const int *order,int count,CubeVec camera,
                            int focus,float pane) {
  if(!crystalReady || !cubeWorkReady || count>CUBE_DRAW_CAPACITY ||
     !bindTextureSafe(gsGlobal,crystalBump) || !bindTextureSafe(gsGlobal,crystalReflection))
    return 0;
  GSTEXTURE saved[2]={cubeWork[0],cubeWork[1]};
  cubeScreen=(GSTEXTURE){.Width=gsGlobal->Width,.Height=gsGlobal->Height,
    .PSM=gsGlobal->PSM,.TBW=gsGlobal->Width/64,.Vram=gsGlobal->ScreenBuffer[gsGlobal->ActiveBuffer]};
  for(int i=0;i<2;i++) {
    cubeWork[i].Width/=2;cubeWork[i].Height/=2;cubeWork[i].TBW/=2;
  }
  cubeWork[0].Vram=crystalScratch;
  // Only the expanding submenu portal takes priority over physical depth.
  int portal=pane>0 && focus>=0 && focus<count?focus:-1;
  for(int k=0;k<count;k++) {
    int i=order[k];
    if(i!=portal)crystalComposite(&scene[i],camera);
  }
  if(portal>=0 && pane<1)crystalComposite(&scene[portal],camera);

  // Keep the selection outlines out of the refracted image, focus last.
  for(int k=0;k<=count;k++) {
    int i=k<count?order[k]:focus;
    if(i<0 || i>=count || (i==focus && (k<count || pane>=1)) || scene[i].fade<=0)continue;
    float highlight=scene[i].highlight;
    if(i==focus)scene[i].highlight*=1-pane;
    cubeGlassHighlight(&scene[i],camera);
    scene[i].highlight=highlight;
  }
  memcpy(cubeWork,saved,sizeof(saved));
  return 1;
}
