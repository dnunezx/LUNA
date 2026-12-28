/* Nexus top_list and parts/scroll_bar. Every viewport owns its movement
 * and fade clocks, even when a dialog redraws another list underneath it. */
extern const u32 nexusBarGlow[],nexusBarRail[],nexusBarThumb[];
static GSTEXTURE nexusBarTextures[3];

static void nexusScrollbarClose(void) {
  for(int i=0;i<3;i++) {
    GSTEXTURE *t=&nexusBarTextures[i];
    if(t->Mem)gsKit_TexManager_free(gsGlobal,t);
  }
  memset(nexusBarTextures,0,sizeof(nexusBarTextures));
}

static int nexusScrollbarBind(void) {
  static u32 glow[256] __attribute__((aligned(128)));
  static u32 thumb[256] __attribute__((aligned(128)));
  static const struct { const u32 *pixels; int stride,rows; u32 *mask; } data[]={
    {nexusBarGlow,80,248,glow},{nexusBarRail,16,264,NULL},{nexusBarThumb,16,24,thumb}
  };
  for(int i=0;i<3;i++) {
    GSTEXTURE *t=&nexusBarTextures[i];
    if(!t->Mem) {
      int width=data[i].stride,height=data[i].rows;
      const u32 *palette=data[i].pixels+width*height/4;
      if(data[i].mask) {
        // Blue is the brightest channel throughout both Nexus palettes.
        // Keep its intensity and the original alpha, then tint with the label ink.
        for(int k=0;k<256;k++) {
          u32 level=(palette[k]>>16)&255;
          data[i].mask[k]=(palette[k]&0xff000000u)|level*0x010101u;
        }
        palette=data[i].mask;
      }
      *t=(GSTEXTURE){.Width=width,.Height=height,.PSM=GS_PSM_T8,
        .Mem=(u32 *)data[i].pixels,.Clut=(u32 *)palette,
        .ClutPSM=GS_PSM_CT32,.ClutStorageMode=GS_CLUT_STORAGE_CSM1,
        .Filter=GS_FILTER_LINEAR,.Delayed=GS_SETTING_ON};
    }
    if(!bindTextureSafe(gsGlobal,t))return 0;
  }
  return 1;
}

static void nexusScrollbarExit(LunaScrollbar *bar,uint32_t now) {
  if(!bar->active)return;
  bar->leaving=1;
  bar->exitStart=now;
  bar->exitAlpha=cubeClamp((now-bar->entered)/800.0f);
}

// The first length update uses Nexus's mode 6. Later AnimMoveLine and
// AnimScale commands use linear 100 ms segments from the current pose.
static float nexusBarReveal(uint32_t elapsed,int fps) {
  if(elapsed>=500)return 1;
  int ticks=elapsed*fps/1000,frames=fps/10;
  float gain=1/((frames-5)*.333333f+2.2f),u=0;
  for(int i=1;i<=ticks;i++)
    u+=(1-u)*gain*fminf(1,.05f+.95f*1.3f*i/frames);
  return u;
}

// Positions and lengths are fractions of the rail. An interrupted glide
// restarts from its current pose, including during a change of row count.
static void nexusScrollbarStep(LunaScrollbar *bar,uint32_t now,float y,float h) {
  if(!bar->active) {
    *bar=(LunaScrollbar){.active=1,.entered=now,.changed=now,.fromH=1,.targetY=y,.targetH=h};
  }
  if(lunaAnimationEffects()<=0 || lunaAnimationInstant(LUNA_ANIM_MENU_MOVE)) {
    bar->y=bar->fromY=bar->targetY=y;
    bar->h=bar->fromH=bar->targetH=h;
    return;
  }
  uint32_t elapsed=now-bar->changed;
  float t=bar->changed==bar->entered?
      nexusBarReveal(elapsed,gsGlobal->Mode==GS_MODE_PAL?50:60):cubeClamp(elapsed/100.0f);
  bar->y=bar->fromY+(bar->targetY-bar->fromY)*t;
  bar->h=bar->fromH+(bar->targetH-bar->fromH)*t;
  if(y!=bar->targetY || h!=bar->targetH) {
    bar->changed=now;
    bar->fromY=bar->y;bar->fromH=bar->h;
    bar->targetY=y;bar->targetH=h;
  }
}

static void nexusScrollbarDraw(LunaScrollbar *bar,float x,float top,float height,int right,
                               int total,int first,int visible,int z,float opacity) {
  if(visible<=0 || total<=visible || height<=0) {
    *bar=(LunaScrollbar){0};
    return;
  }
  if(opacity<=0)return;
  uint32_t now=uiNowMs();
  float alpha;
  if(bar->leaving) {
    alpha=bar->exitAlpha*(1-cubeClamp((now-bar->exitStart)/500.0f));
  } else {
    float length=fminf(1,fmaxf(cubeSY(20)/height,(float)visible/total));
    float position=cubeClamp((float)first/(total-visible))*(1-length);
    nexusScrollbarStep(bar,now,position,length);
    alpha=cubeClamp((now-bar->entered)/800.0f);
  }
  alpha*=cubeClamp(opacity);
  if(alpha<1.0f/128)return;

  float y=top+bar->y*height,h=height*bar->h;
  float half=cubeSX(2.5f),bottom=top+height;
  uint64_t color=menuInk(0,alpha),blend=gsGlobal->PrimAlpha;
  int enabled=gsGlobal->PrimAlphaEnable,pabe=gsGlobal->PABE;
  GSTEST test=*gsGlobal->Test;
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  gsKit_set_test(gsGlobal,GS_ATEST_OFF);
  cubeBlend(2);
  if(nexusScrollbarBind()) {
    // Mirror the asymmetric wash and white rail toward the list.
    float glowX=x+cubeSX(right?-22:22),railX=x+cubeSX(right?-2:2);
    gsKit_prim_sprite_texture(gsGlobal,&nexusBarTextures[0],glowX-cubeSX(24),top,right?67.5f:.5f,.5f,
        glowX+cubeSX(24),bottom,right?.5f:67.5f,241.5f,z,color);
    gsKit_prim_sprite_texture(gsGlobal,&nexusBarTextures[1],railX-half,top,right?14.5f:.5f,.5f,
        railX+half,bottom,right?.5f:14.5f,260.5f,z,cubeColor(128,128,128,alpha));
    // Preserve the two ten-unit caps. Only the midpoint stretches.
    float cap=fminf(cubeSY(10),h*.5f);
    float edges[]={y,y+cap,y+h-cap,y+h};
    const float v[]={.5f,10,10,19.5f};
    for(int i=0;i<3;i++) {
      if(edges[i]>=edges[i+1])continue;
      gsKit_prim_sprite_texture(gsGlobal,&nexusBarTextures[2],x-half,edges[i],.5f,v[i],
          x+half,edges[i+1],6.5f,v[i+1],z,color);
    }
  } else {
    // Keep the position visible if the GS cannot bind the shared textures.
    gsKit_prim_sprite(gsGlobal,x-1,top,x+1,bottom,z,cubeColor(128,128,128,.35f*alpha));
    gsKit_prim_sprite(gsGlobal,x-half,y,x+half,y+h,z,color);
  }
  gsKit_set_primalpha(gsGlobal,blend,pabe);
  gsGlobal->PrimAlphaEnable=enabled;
  *gsGlobal->Test=test;
  gsKit_set_test(gsGlobal,test.ATE?GS_ATEST_ON:GS_ATEST_OFF);
}

static void nexusHubScrollbarDraw(CubeMenu *m,float opacity) {
  // top_list extends one full pitch beyond the first and last row centers.
  float top=m->listTop+m->listLine*.5f-m->listStep;
  nexusScrollbarDraw(&m->scrollbar,cubeSX(.047f*640),cubeSY(top),cubeSY((m->itemCount+1)*m->listStep),
                     0,m->totalRows,m->firstRow,m->itemCount,6,opacity);
}

void uiListScrollbarDraw(LunaScrollbar *bar,int left,int top,int bottom,
                         int total,int first,int visible,int z,float opacity) {
  nexusScrollbarDraw(bar,left+3,top,bottom-top,1,total,first,visible,z,opacity);
}
