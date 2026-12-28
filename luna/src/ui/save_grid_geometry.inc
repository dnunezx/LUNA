// Save grid only. Tile corners run clockwise from the upper left.
typedef struct { float x,y; } SaveTilePoint;
typedef struct {
  SaveTilePoint corner[4];
  float x,y,size;
} SaveTile;

// Nexus browser_thumb rotates the whole grid by Ry(.35) * Rx(-.75).
// One unit is the 92-unit browser_grid pitch. Screen Y points down, Z
// points toward the viewer. Use a longer lens and compensate vertically
// for LUNA's square pane so the back row still fits upright save artwork.
static SaveTilePoint saveTilePoint(int left,int top,int step,float x,float y,float z,
                                   float *scale) {
  const float cx=.73168887f,sx=.68163876f; // cos(.75), sin(.75)
  const float cy=.93937271f,sy=.34289781f; // cos(.35), sin(.35)
  float depth=sx*y+cx*z;
  float k=step*7.3f/(7.3f-(cy*depth-sy*x));
  if(scale)*scale=k;
  return (SaveTilePoint){left+1.39f*step+.83f*(cy*x+sy*depth)*k,
                         top+1.38f*step+1.18f*(cx*y-sx*z)*k};
}

static SaveTile saveTileProject(int left,int top,int step,int col,float row,float lift) {
  // Limit the lift so the selected back corner stays inside the pane.
  float x=col-1,y=row-1,z=.18f*lift,scale;
  const float half=.445f;
  SaveTile tile;
  tile.corner[0]=saveTilePoint(left,top,step,x-half,y-half,z,NULL);
  tile.corner[1]=saveTilePoint(left,top,step,x+half,y-half,z,NULL);
  tile.corner[2]=saveTilePoint(left,top,step,x+half,y+half,z,NULL);
  tile.corner[3]=saveTilePoint(left,top,step,x-half,y+half,z,NULL);
  SaveTilePoint center=saveTilePoint(left,top,step,x,y,z,&scale);
  tile.x=center.x;
  tile.y=center.y-.02f*scale;
  tile.size=(.54f+.035f*lift)*scale;
  return tile;
}

// Screen-space insets meet at a common corner. Sharing vertices keeps the
// four coverage strips watertight even as their projected slopes change.
static SaveTilePoint saveTileInset(SaveTilePoint p,SaveTilePoint a,SaveTilePoint b,
                                   float da,float db) {
  return (SaveTilePoint){p.x+a.x*da+b.x*db,p.y+a.y*da+b.y*db};
}

static void saveTilePlate(const SaveTilePoint inner[4],const SaveTilePoint outer[4],
                          uint64_t top,uint64_t bottom) {
  gsKit_prim_quad_gouraud(gsGlobal,inner[0].x,inner[0].y,inner[1].x,inner[1].y,
                         inner[3].x,inner[3].y,inner[2].x,inner[2].y,2,top,top,bottom,bottom);
  for(int i=0;i<4;i++) {
    int j=(i+1)&3;
    uint64_t a=i<2?top:bottom,b=j<2?top:bottom;
    gsKit_prim_quad_gouraud(gsGlobal,inner[i].x,inner[i].y,inner[j].x,inner[j].y,
                           outer[i].x,outer[i].y,outer[j].x,outer[j].y,
                           2,a,b,a&0xffffff,b&0xffffff);
  }
}

// The two Nexus tile textures light complementary edges. Fade the glass
// toward the menu accent on lift. The moving focus plane is drawn separately.
static uint64_t saveTileLight(uint64_t glass,const float *accent,float lift,int alpha) {
  float base=1-lift;
  int red=(int)((glass&255)*base+255*accent[0]*lift);
  int green=(int)(((glass>>8)&255)*base+255*accent[1]*lift);
  int blue=(int)(((glass>>16)&255)*base+255*accent[2]*lift);
  return GS_SETREG_RGBA(red,green,blue,alpha);
}

static void saveTileRim(const SaveTilePoint outside[4],const SaveTilePoint peak[4],
                        const SaveTilePoint inside[4],const uint64_t color[4]) {
  for(int i=0;i<4;i++) {
    int j=(i+1)&3;
    uint64_t a=color[i],b=color[j];
    gsKit_prim_quad_gouraud(gsGlobal,outside[i].x,outside[i].y,outside[j].x,outside[j].y,
                           peak[i].x,peak[i].y,peak[j].x,peak[j].y,3,a&0xffffff,b&0xffffff,a,b);
    gsKit_prim_quad_gouraud(gsGlobal,peak[i].x,peak[i].y,peak[j].x,peak[j].y,
                           inside[i].x,inside[i].y,inside[j].x,inside[j].y,3,a,b,a&0xffffff,b&0xffffff);
  }
}

static void saveTileDraw(const SaveTile *tile,float lift,float opacity) {
  if(opacity<=0)return;
  const SaveTilePoint *p=tile->corner;
  SaveTilePoint normal[4],inner[4],outer[4],crest[4],rimIn[4],rimOut[4];
  SaveTilePoint bevelIn[4],bevelOut[4];
  // Horizontal glints span both interlaced fields.
  float glint=gsGlobal->Interlace==GS_INTERLACED?2.0f:1.25f;
  const float radius[4]={glint,1.25f,2,2},offset[4]={.5f,.5f,-.5f,1};
  for(int i=0;i<4;i++) {
    int j=(i+1)&3;
    float dx=p[j].x-p[i].x,dy=p[j].y-p[i].y;
    float inv=1.0f/sqrtf(fmaxf(1,dx*dx+dy*dy));
    normal[i]=(SaveTilePoint){-dy*inv,dx*inv};
  }
  for(int i=0;i<4;i++) {
    int prev=(i+3)&3;
    SaveTilePoint u=normal[prev],v=normal[i];
    // Resolve the inset along each adjacent edge independently. Limit
    // the miter in case the tray is ever viewed nearly edge-on.
    float dot=u.x*v.x+u.y*v.y,inv=1.0f/fmaxf(.5f,1-dot*dot);
    SaveTilePoint a={(u.x-v.x*dot)*inv,(u.y-v.y*dot)*inv};
    SaveTilePoint b={(v.x-u.x*dot)*inv,(v.y-u.y*dot)*inv};
    inner[i]=saveTileInset(p[i],a,b,.8f,.8f);
    outer[i]=saveTileInset(p[i],a,b,-.8f,-.8f);
    crest[i]=saveTileInset(p[i],a,b,offset[prev],offset[i]);
    rimIn[i]=saveTileInset(crest[i],a,b,radius[prev],radius[i]);
    rimOut[i]=saveTileInset(crest[i],a,b,-radius[prev],-radius[i]);
    bevelIn[i]=saveTileInset(p[i],a,b,8,8);
    bevelOut[i]=saveTileInset(p[i],a,b,-3,-3);
  }
  float strength=opacity*(.8f+.2f*lift);
  saveTilePlate(inner,outer,glassLightColor(106,178,219,(int)(24*strength)),
                glassPresetColor(9,27,51,(int)(36*strength)));
  const float *accent=uiMenuAccentRGB(0);
  uint64_t edge=glassLightColor(96,160,235,128),light=glassLightColor(182,228,255,128);
  uint64_t bevel[4],rim[4];
  // A broad translucent bevel under a narrower glint. Shared corner
  // intensities let the brighter upper-left side flow into the other edges.
  static const float weight[4]={1,.76f,.43f,.80f};
  for(int i=0;i<4;i++) {
    float a=strength*weight[i];
    bevel[i]=saveTileLight(edge,accent,lift,(int)(32*a+.5f));
    rim[i]=saveTileLight(light,accent,.55f*lift,(int)(44*a+.5f));
  }
  saveTileRim(bevelOut,crest,bevelIn,bevel);
  saveTileRim(rimOut,crest,rimIn,rim);
}
