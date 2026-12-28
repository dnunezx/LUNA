/* The category menu and its page each use a bounded indexed texture.
 * One neutral mask serves both the shadow and the accent, including DejaVu.
 * This runs inside graphics.c so it can use the resident font's CPU pixels. */
#include "ui/nexus_glyphs.h"

enum { MENU_SIDE=256, MENU_STRIDE=23, MENU_MAX_WIDTH=MENU_SIDE-2 };
// A wide page title continues from slot 1 into slot 2, with one texel of
// linear-filter padding on either side of the join.
enum { MENU_TILE_ROWS=MENU_STRIDE+1, MENU_TILE_OFFSET=MENU_TILE_ROWS*MENU_SIDE-MENU_MAX_WIDTH };
// The first two slots also fit heading-sized capitals with accents.
_Static_assert(LUNA_MENU_TEXT_SLOTS*MENU_STRIDE+3<=MENU_SIDE,"Menu line atlas capacity");
typedef struct {
  LunaMenuLine line;
  int heading,limit;
  UIFont face;
  char text[256];
} MenuLineSlot;
typedef struct {
  GSTEXTURE texture;
  MenuLineSlot slots[LUNA_MENU_TEXT_SLOTS];
  int dirty;
} MenuTextAtlas;
static MenuTextAtlas menuAtlases[2];
static MenuTextAtlas *menuText=&menuAtlases[0];

void uiMenuTextPage(int page) {
  // A queued inline upload can still reference the other menu's CPU pixels.
  menuText=&menuAtlases[!!page];
}

void uiMenuTextClose(void) {
  for(int i=0;i<2;i++) {
    GSTEXTURE *t=&menuAtlases[i].texture;
    if(!t->Mem)continue;
    gsKit_TexManager_free(gsGlobal,t);
    free(t->Mem);
  }
  memset(menuAtlases,0,sizeof(menuAtlases));
  uiMenuTextPage(0);
}

static int menuTextInit(void) {
  if(menuText->texture.Mem)return 1;
  const size_t size=MENU_SIDE*MENU_SIDE;
  unsigned char *pixels=memalign(128,size+1024);
  if(!pixels)return 0;
  memset(pixels,0,size);
  u32 *palette=(u32 *)(pixels+size);
  for(unsigned i=0;i<256;i++) {
    unsigned index=(i&~24U)|((i&8)<<1)|((i&16)>>1);
    palette[index]=0xffffffU|((i>>1)<<24);
  }
  menuText->texture=(GSTEXTURE){.Width=MENU_SIDE,.Height=MENU_SIDE,.PSM=GS_PSM_T8,
    .Mem=(u32 *)pixels,.Clut=palette,.ClutPSM=GS_PSM_CT32,
    .ClutStorageMode=GS_CLUT_STORAGE_CSM1,.Filter=GS_FILTER_LINEAR,.Delayed=GS_SETTING_ON};
  return 1;
}

static const NexusGlyph *menuGlyph(int heading,uint32_t code) {
  const NexusGlyph *glyphs=nexusGlyphs[heading];
  if(code>=32 && code<=126)return &glyphs[code-32];
  int lo=95,hi=NEXUS_GLYPH_COUNT;
  while(lo<hi) {
    int mid=(lo+hi)/2;
    if(glyphs[mid].code<code)lo=mid+1;
    else hi=mid;
  }
  return lo<NEXUS_GLYPH_COUNT && glyphs[lo].code==code?&glyphs[lo]:&glyphs['?'-32];
}

static void menuAddCoverage(uint8_t *dst,int value) {
  int sum=*dst+value;
  *dst=sum>255?255:sum;
}

// Keep the fractional pen and the original integer vertical filter. Rounding
// each advance before composing the line visibly changes the longer labels.
static void menuRasterGlyph(uint8_t *dst,const NexusGlyph *g,int x,int y,int width,int height) {
  int col=(x>>6)+2,frac=x&63;
  const uint8_t *mask=nexusMasks+g->offset;
  for(int v=-1;v<=g->h;v++) {
    int ty=y+v;
    if(ty<=0 || ty>=height-1)continue;
    for(int u=0;u<g->w;u++) {
      int tx=col+u;
      if(tx<=0 || tx>=width-1)continue;
      int a=v>0?mask[(v-1)*g->w+u]:0;
      int b=v>=0 && v<g->h?mask[v*g->w+u]:0;
      int c=v+1<g->h?mask[(v+1)*g->w+u]:0;
      int coverage=a/4+b-2*(b/4)+c/4;
      int right=frac*coverage/64;
      uint8_t *out=dst+ty*MENU_SIDE+tx;
      if(tx>=MENU_MAX_WIDTH)out+=MENU_TILE_OFFSET;
      menuAddCoverage(out,coverage-right);
      if(tx==MENU_MAX_WIDTH-1)out+=MENU_TILE_OFFSET;
      menuAddCoverage(out+1,right);
    }
  }
}

// Passing a null destination measures exactly the same run used for drawing.
static int menuLineRun(const char *text,int heading,uint8_t *dst,int width,int height) {
  const char *p=text;
  if(activeUIFont==UI_FONT_PSBBN) {
    int pen=0;
    while(*p) {
      int first=p==text;
      const NexusGlyph *g=menuGlyph(heading,lunaUTF8Next(&p));
      if(first)pen=-g->bx;
      if(dst)menuRasterGlyph(dst,g,pen+(first?0:32)+g->left*64,
                             height+nexusDescender[heading]/64-2-g->top,width,height);
      pen+=g->advance+64;
    }
    return pen/64+3;
  }
  int pen=1,extent=0;
  while(*p) {
    const BMFontChar *g=getGlyph(lunaUTF8Next(&p));
    if(!g)g=getGlyph('?');
    if(!g)continue;
    int left=pen+g->xoffset;
    if(dst) {
      const GSTEXTURE *page=fontPages[g->page];
      const u32 *pixels=page->Mem;
      for(int v=0;v<g->height;v++) {
        int y=1+g->yoffset+v;
        if(y<0 || y>=height)continue;
        for(int u=0;u<g->width;u++) {
          int x=left+u;
          if(x<0 || x>=width)continue;
          unsigned a=pixels[(g->y+v)*page->Width+g->x+u]>>24;
          menuAddCoverage(dst+y*MENU_SIDE+x,2*a);
        }
      }
    }
    if(left+g->width>extent)extent=left+g->width;
    pen+=g->xadvance;
  }
  return (pen>extent?pen:extent)+1;
}

const LunaMenuLine *uiMenuLine(int slot,const char *text,int heading,int limit) {
  if((unsigned)slot>=LUNA_MENU_TEXT_SLOTS || !text || !fontPages || !menuTextInit())return NULL;
  int wide=menuText==&menuAtlases[1] && slot==1 && heading && activeUIFont==UI_FONT_PSBBN;
  int capacity=wide?2*MENU_MAX_WIDTH:MENU_MAX_WIDTH;
  if(limit>capacity)limit=capacity;
  MenuLineSlot *s=&menuText->slots[slot];
  heading=!!heading;
  if(s->line.h && s->face==activeUIFont && s->heading==heading && s->limit==limit &&
     !strcmp(s->text,text))return &s->line;
  char fitted[sizeof(s->text)];
  size_t n=strcspn(text,"\n");
  if(n>=sizeof(fitted))n=sizeof(fitted)-1;
  memcpy(fitted,text,n);fitted[n]=0;
  int width=menuLineRun(fitted,heading,NULL,0,0);
  if(width>limit || text[n]) {
    if(n>sizeof(fitted)-4)n=sizeof(fitted)-4;
    do {
      while(n && ((unsigned char)text[n]&0xc0)==0x80)n--;
      memcpy(fitted+n,"...",4);
      width=menuLineRun(fitted,heading,NULL,0,0);
      if(width<=limit)break;
      if(!n)return NULL;
      n--;
    } while(1);
  }
  int height=font->lineHeight+2;
  if(activeUIFont==UI_FONT_PSBBN) {
    int top=nexusAscender[heading]/64;
    for(const char *p=fitted;*p;) {
      const NexusGlyph *g=menuGlyph(heading,lunaUTF8Next(&p));
      if(g->top>top)top=g->top;
    }
    height=top-nexusDescender[heading]/64+3;
  }
  int stride=MENU_STRIDE+(slot<2);
  if(height>stride || (width>MENU_MAX_WIDTH && height>MENU_STRIDE))return NULL;
  int y=slot*MENU_STRIDE+(slot<2?slot:2)+1;
  uint8_t *base=(uint8_t *)menuText->texture.Mem+y*MENU_SIDE;
  // The Interface preview uses slot 2 for its enabled sample. Invalidate
  // both ways so a return to either screen always restores the right mask.
  if(width>MENU_MAX_WIDTH)menuText->slots[2].line.h=0;
  if(slot==2 && menuText->slots[1].line.w>MENU_MAX_WIDTH)menuText->slots[1].line.h=0;
  memset(base,0,MENU_SIDE*(stride+(width>MENU_MAX_WIDTH?MENU_STRIDE:0)));
  menuLineRun(fitted,heading,base+1,width,height);
  if(width>MENU_MAX_WIDTH) {
    for(int row=0;row<height;row++) {
      uint8_t *first=base+row*MENU_SIDE,*next=first+MENU_TILE_ROWS*MENU_SIDE;
      first[MENU_SIDE-1]=next[1];
      next[0]=first[MENU_MAX_WIDTH];
    }
  }
  s->line=(LunaMenuLine){y,width,height};
  s->heading=heading;s->limit=limit;s->face=activeUIFont;
  snprintf(s->text,sizeof(s->text),"%s",text);
  menuText->dirty=1;
  return &s->line;
}

int uiMenuTextBind(void) {
  if(!menuText->texture.Mem)return 0;
  if(menuText->dirty) {
    if(menuText->texture.Vram)gsKit_TexManager_invalidate(gsGlobal,&menuText->texture);
    menuText->dirty=0;
  }
  return bindTextureSafe(gsGlobal,&menuText->texture);
}

void uiMenuLineDraw(const LunaMenuLine *line,float cx,float cy,uint64_t color) {
  float x=cx-line->w*.5f,y=cy-line->h*.5f;
  float sx=gsGlobal->Width/640.f,sy=gsGlobal->Height/480.f;
  for(int start=0,v=line->y;start<line->w;start+=MENU_MAX_WIDTH,v+=MENU_TILE_ROWS) {
    int w=line->w-start;
    if(w>MENU_MAX_WIDTH)w=MENU_MAX_WIDTH;
    gsKit_prim_sprite_texture(gsGlobal,&menuText->texture,(x+start)*sx,y*sy,1,v,
        (x+start+w)*sx,(y+line->h)*sy,1+w,v+line->h,6,color);
  }
}

// Dense rows use the active BMFont directly. No line slots or texture uploads
// are needed when a value changes or a long list scrolls.
typedef struct {
  const char *end;
  int pen,left,right,dots;
} MenuInkRun;

static const BMFontChar *menuInkGlyph(const char **p) {
  const BMFontChar *g=getGlyph(lunaUTF8Next(p));
  return g?g:getGlyph('?');
}

static void menuInkExtend(MenuInkRun *run,const BMFontChar *g,int count) {
  int left=run->pen+g->xoffset;
  int right=left+(count-1)*g->xadvance+g->width;
  run->pen+=count*g->xadvance;
  if(left<run->left)run->left=left;
  if(right>run->right)run->right=right;
  if(run->pen>run->right)run->right=run->pen;
}

// Keep the latest whole-character cut which still admits the ellipsis.
// DejaVu can extend beyond either end of the pen interval.
static MenuInkRun menuInkFit(const char *text,int limit) {
  MenuInkRun run={.end=text},fitted={0};
  if(!text || !*text || limit<=0)return fitted;
  const BMFontChar *dot=getGlyph('.');
  while(*run.end) {
    if(dot) {
      MenuInkRun candidate=run;
      menuInkExtend(&candidate,dot,3);
      if(candidate.right-candidate.left<=limit) {
        fitted=candidate;
        fitted.dots=3;
      }
    }
    if(*run.end=='\n' || *run.end=='\r')return fitted;
    const BMFontChar *g=menuInkGlyph(&run.end);
    if(g)menuInkExtend(&run,g,1);
    if(run.right-run.left>limit)return fitted;
  }
  return run;
}

int uiMenuInkWidth(const char *text,int maxWidth) {
  MenuInkRun run=menuInkFit(text,maxWidth);
  return run.right-run.left;
}

static MenuInkRun menuInkFullLine(const char *text) {
  MenuInkRun run={.end=text};
  while(run.end && *run.end && *run.end!='\n' && *run.end!='\r') {
    const BMFontChar *g=menuInkGlyph(&run.end);
    if(g)menuInkExtend(&run,g,1);
  }
  return run;
}

int uiMenuInkFullWidth(const char *text) {
  MenuInkRun run=menuInkFullLine(text);
  return run.right-run.left;
}

static void menuInkPass(const MenuInkRun *run,const char *p,int x,int y,int minX,int right,
                        int z,uint64_t color) {
  int dots=run->dots;
  while(p<run->end || dots) {
    const BMFontChar *g;
    if(p<run->end)g=menuInkGlyph(&p);
    else {g=getGlyph('.');dots--;}
    if(!g)continue;
    int left=x+g->xoffset;
    if(left>=right)break;
    if(left>=minX && left+g->width<=right)drawGlyph(g,x,y,z,color);
    else if(g->width && left+g->width>minX) {
      // A scrolling title can clip at either edge, including the offset shadow.
      int x1=left<minX?minX:left,x2=left+g->width>right?right:left+g->width;
      float scale=(g->width+1.f)/g->width;
      int top=y+g->yoffset;
      gsKit_prim_sprite_texture(gsGlobal,fontPages[g->page],x1,top,g->x+(x1-left)*scale,g->y,
          x2,top+g->height,g->x+(x2-left)*scale,g->y+g->height+1,z,color);
    }
    x+=g->xadvance;
  }
}

static void menuInkRender(const MenuInkRun *run,int left,int top,int right,int z,
                          const char *text,int x,int role,float opacity) {
  if(opacity>1)opacity=1;
  GSTEST test=*gsGlobal->Test;
  uint64_t blend=gsGlobal->PrimAlpha;
  int enabled=gsGlobal->PrimAlphaEnable,pabe=gsGlobal->PABE;
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  beginFontDraw();
  int alpha=(int)(opacity*128);
  uint64_t color=GS_SETREG_RGBA(128,128,128,alpha);
  if(role!=LUNA_INK_HEADING) {
    int shadow=(int)(.371f*opacity*128);
    if(shadow)menuInkPass(run,text,x+2,top+2,left,right,z,GS_SETREG_RGBA(0,0,0,shadow));
    const float *rgb=uiMenuAccentRGB(role==LUNA_INK_DISABLED);
    color=GS_SETREG_RGBA((int)(rgb[0]*128),(int)(rgb[1]*128),(int)(rgb[2]*128),alpha);
    gsKit_set_primalpha(gsGlobal,GS_SETREG_ALPHA(0,2,0,1,128),0);
  }
  menuInkPass(run,text,x,top,left,right,z,color);
  gsKit_set_primalpha(gsGlobal,blend,pabe);
  gsGlobal->PrimAlphaEnable=enabled;
  *gsGlobal->Test=test;
  gsKit_set_test(gsGlobal,test.ATE?GS_ATEST_ON:GS_ATEST_OFF);
}

void uiMenuInkDraw(int left,int top,int right,int z,const char *text,
                   int rightAligned,int role,float opacity) {
  if(!fontPages || right<=left || !(opacity>0))return;
  MenuInkRun run=menuInkFit(text,right-left);
  if(run.right<=run.left)return;
  int x=rightAligned?right-run.right:left-run.left;
  menuInkRender(&run,left,top,right,z,text,x,role,opacity);
}

void uiMenuInkMarquee(int left,int top,int right,int z,const char *text,int scrollX,float opacity) {
  if(!fontPages || !text || !*text || right<=left || !(opacity>0))return;
  MenuInkRun run=menuInkFullLine(text);
  menuInkRender(&run,left,top,right,z,text,left-run.left-scrollX,LUNA_INK_LABEL,opacity);
}
