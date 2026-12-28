/* Nexus top_list uses a textured plane as the focus target. The texture
 * is shared, while each owner retains its own position and pulse clock. */
#include "ui/menu_accent.h"
#include "ui/menu_focus.h"
#include "ui/menu_focus_colors.h"
#include "ui/settings_focus.h"
#include "ui/texture_budget.h"

static GSTEXTURE menuFocusTexture;

void uiMenuFocusClose(void) {
  if(!menuFocusTexture.Mem)return;
  gsKit_TexManager_free(gsGlobal,&menuFocusTexture);
  memset(&menuFocusTexture,0,sizeof(menuFocusTexture));
}

static int menuFocusBind(void) {
  LunaMenuAccent accent=uiMenuAccent();
  const u32 *palette=settingsFocusData+1024;
  if(accent>LUNA_ACCENT_CLASSIC && accent<LUNA_ACCENT_COUNT)
    palette=menuFocusColors[accent-1];
  // Accent changes are applied between frames. Release the old GS allocation
  // so the texture manager uploads the new CLUT before drawing this frame.
  if(menuFocusTexture.Clut!=palette) {
    uiMenuFocusClose();
    menuFocusTexture=(GSTEXTURE){
      .Width=64,.Height=64,.PSM=GS_PSM_T8,.Mem=(u32 *)settingsFocusData,
      .Clut=(u32 *)palette,.ClutPSM=GS_PSM_CT32,
      .ClutStorageMode=GS_CLUT_STORAGE_CSM1,.Filter=GS_FILTER_LINEAR,.Delayed=GS_SETTING_ON};
  }
  return bindTextureSafe(gsGlobal,&menuFocusTexture);
}

static float menuFocusEase(float t) {
  /* Angular mode 5 uses a 16-bit turn. */
  if(t<=0 || t>=1)return cubeClamp(t);
  int angle=(int)((t-.5f)*3.14592004f*32768/CUBE_PI);
  return .5f+.5f*sinf(angle*CUBE_PI/32768);
}

int uiMenuFocusDraw(LunaMenuFocus *state,int selected,int repeated,
                    float centerX,float centerY,float width,float height,float opacity) {
  return uiMenuFocusDrawZ(state,selected,repeated,centerX,centerY,width,height,opacity,6);
}

int uiMenuFocusDrawZ(LunaMenuFocus *state,int selected,int repeated,
                     float centerX,float centerY,float width,float height,float opacity,int z) {
  return uiMenuFocusPlaneDraw(state,selected,repeated?80:160,centerX,centerY,
                             width+60,height+60,opacity,z);
}

int uiMenuFocusPlaneDraw(LunaMenuFocus *state,int selected,uint32_t moveMs,
                        float centerX,float centerY,float width,float height,float opacity,int z) {
  const uint32_t now=lunaAnimationNow(LUNA_ANIM_CLOCK_EFFECT,uiNowMs());
  const int animate=lunaAnimationEffects()>0 && !lunaAnimationInstant(LUNA_ANIM_MENU_MOVE);
  LunaMenuFocusPlane p={centerX,centerY,width,height,.48f};
  if(!state->active || !animate) {
    // Follow the page fade on entry. Clear any pending move while effects
    // are off so enabling them again cannot replay a contraction.
    *state=(LunaMenuFocus){.active=1,.selected=selected,.start=now,.current=p,.from=p};
  } else if(selected!=state->selected) {
    state->from=state->current;
    state->tangentX=.2f*state->dx;
    state->tangentY=.2f*state->dy;
    state->start=now;
    state->duration=moveMs;
    state->selected=selected;
  }
  /* top_list sends .8 times the press or repeat interval. At halfway
   * parts/focus contracts to a transparent 50x50 plane. */
  const uint32_t duration=state->duration,mid=duration/2;
  uint32_t elapsed=lunaAnimationElapsed(LUNA_ANIM_MENU_MOVE,now-state->start);
  if(!animate)p.alpha=.4f;
  else if(elapsed<duration) {
    const LunaMenuFocusPlane a=state->from;
    float t=menuFocusEase((float)elapsed/duration),u=cubeSmooth(t),v=t*(1-t)*(1-t);
    p.x=a.x+(centerX-a.x)*u+state->tangentX*v;
    p.y=a.y+(centerY-a.y)*u+state->tangentY*v;
    if(elapsed<mid) {
      float half=(float)elapsed/mid,scale=menuFocusEase(half);
      p.w=a.w+(50-a.w)*scale;p.h=a.h+(50-a.h)*scale;
      p.alpha=a.alpha*(1-sqrtf(half));
    } else {
      float half=(float)(elapsed-mid)/mid,scale=menuFocusEase(half);
      p.w=50+(p.w-50)*scale;p.h=50+(p.h-50)*scale;
      p.alpha=.48f*half*half;
    }
  } else {
    /* The first pulse leg targets the same high alpha as the reveal. */
    if(elapsed>=duration+1200) {
      uint32_t phase=(elapsed-duration-1200)%2400;
      float t=(phase<1200?phase:2400-phase)/1200.0f;
      p.alpha=.48f-.16f*menuFocusEase(t);
    }
  }
  state->dx=p.x-state->current.x;
  state->dy=p.y-state->current.y;
  state->current=p;
  if(opacity*p.alpha<1.0f/128)return 1;
  if(!menuFocusBind())return 0;

  /* MGNT splits both UV axes at the midpoint. MGN preserves circular ends
   * by giving each cap half the shorter side in design coordinates. */
  float r=.5f*fminf(p.w,p.h),left=p.x-p.w*.5f,right=p.x+p.w*.5f;
  float top=p.y-p.h*.5f,bottom=p.y+p.h*.5f;
  float x[]={cubeSX(left),cubeSX(left+r),cubeSX(right-r),cubeSX(right)};
  float y[]={cubeSY(top),cubeSY(top+r),cubeSY(bottom-r),cubeSY(bottom)};
  const float uv[]={3,32,32,61};
  uint64_t color=cubeColor(128,128,128,p.alpha*opacity),blend=gsGlobal->PrimAlpha;
  int pabe=gsGlobal->PABE,enabled=gsGlobal->PrimAlphaEnable;
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  cubeBlend(2);
  for(int j=0;j<3;j++)for(int i=0;i<3;i++) {
    if(x[i+1]<=x[i] || y[j+1]<=y[j])continue;
    gsKit_prim_sprite_texture(gsGlobal,&menuFocusTexture,x[i],y[j],uv[i],uv[j],
        x[i+1],y[j+1],uv[i+1],uv[j+1],z,color);
  }
  gsKit_set_primalpha(gsGlobal,blend,pabe);
  gsGlobal->PrimAlphaEnable=enabled;
  return 1;
}
