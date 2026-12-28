/* Category menus and the Interface preview share the actual
 * masks, ink, shadow and focus plane. The surrounding glass keeps its palette. */
#include "ui/menu_text.h"

static uint64_t menuInk(int disabled,float opacity) {
  const float *rgb=uiMenuAccentRGB(disabled);
  return cubeColor((int)(rgb[0]*128),(int)(rgb[1]*128),(int)(rgb[2]*128),opacity);
}

#include "nexus_scrollbar.inc"

static void menuLabelDraw(const LunaMenuLine *line,float x,float y,int disabled,float opacity) {
  uiMenuLineDraw(line,x+2,y+2,cubeColor(0,0,0,.371f*opacity));
  cubeBlend(2);
  uiMenuLineDraw(line,x,y,menuInk(disabled,opacity));
  cubeBlend(1);
}

typedef struct { int top,bottom; } HubRowBounds;

static HubRowBounds hubRowsClip(const CubeMenu *m,float first) {
  if(m->totalRows<=m->itemCount)return (HubRowBounds){0};
  int top=(int)cubeSY(first-m->listStep*.5f);
  int bottom=(int)cubeSY(first+(m->itemCount-.5f)*m->listStep);
  gsKit_set_scissor(gsGlobal,GS_SETREG_SCISSOR(0,gsGlobal->Width-1,top,bottom-1));
  return (HubRowBounds){top,bottom};
}

static void hubRowsFinish(HubRowBounds bounds) {
  if(!bounds.bottom)return;
  gsKit_set_scissor(gsGlobal,GS_SETREG_SCISSOR(0,gsGlobal->Width-1,0,gsGlobal->Height-1));
}

static int hubLabelsDraw(CubeMenu *m,const LunaCubeHub *hub,int firstRow,int pastRow,
                         float opacity,int confirming) {
  uiMenuTextPage(0);
  const LunaMenuLine *title=uiMenuLine(0,lunaText(hub->title),1,254);
  const LunaMenuLine *question=confirming?uiMenuLine(1,lunaText(hub->confirmText),0,254):NULL;
  const LunaMenuLine *rows[CUBE_DRAW_CAPACITY];
  if(!title || (confirming && !question))return 0;
  for(int row=firstRow;row<pastRow;row++) {
    int index=row-firstRow;
    const char *name=hub->literalLabels?hub->labels[row]:lunaText(hub->labels[row]);
    // Keep overlapping rows in their slots as the window moves by one.
    rows[index]=uiMenuLine(2+row%CUBE_DRAW_CAPACITY,name,0,254);
    if(!rows[index])return 0;
  }
  const float center=176,first=m->listTop+m->listLine*.5f;
  // A rapid repeat can put the target just outside the outgoing window.
  int target=m->selected-firstRow;
  if(target<0 || target>=pastRow-firstRow)return 0;
  const LunaMenuLine *label=rows[target];
  float y=first+(m->selected-m->scroll)*m->listStep;
  // The row already carries the scroll motion. Keep the normal pulse and
  // contraction, but don't apply a second position glide to this selection.
  if(m->scrollFrom!=m->firstRow)uiMenuFocusFollow(&m->menuFocus,center,y);
  if(!uiMenuFocusDraw(&m->menuFocus,m->selected,m->settingsRepeat,center,y,
                      label->w,label->h,opacity*cubeListVisibility(m,m->selected)) ||
     !uiMenuTextBind())return 0;
  uint64_t white=cubeColor(128,128,128,opacity);
  cubeBlend(1);
  uiMenuLineDraw(title,center,first-42,white);
  HubRowBounds bounds=hubRowsClip(m,first);
  for(int row=firstRow;row<pastRow;row++) {
    float rowY=first+(row-m->scroll)*m->listStep;
    menuLabelDraw(rows[row-firstRow],center,rowY,0,opacity*cubeListVisibility(m,row));
  }
  hubRowsFinish(bounds);
  if(question)uiMenuLineDraw(question,center,399,white);
  return 1;
}

// Use the same neutral header masks as the hub, with a native glyph fallback.
void uiMenuPageTitle(const char *section,const char *title,float opacity) {
  uiMenuTextPage(1);
  const char *caption=lunaText(section?section:"System Configuration");
  const char *name=lunaText(title);
  const LunaMenuLine *upper=uiMenuLine(0,caption,0,254);
  // Long Game Options prompts can use the full heading span, x=32..506.
  int limit=section && !strcmp(section,"Game Options")?474:254;
  const LunaMenuLine *lower=uiMenuLine(1,name,1,limit);
  if(!upper || !lower || !uiMenuTextBind()) {
    uiMenuInkDraw(cubeSX(32),cubeSY(22),cubeSX(506),6,caption,0,LUNA_INK_HEADING,opacity);
    uiMenuInkDraw(cubeSX(32),cubeSY(50),cubeSX(506),6,name,0,LUNA_INK_HEADING,opacity);
    return;
  }
  uint64_t blend=gsGlobal->PrimAlpha;
  int pabe=gsGlobal->PABE,alpha=gsGlobal->PrimAlphaEnable;
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  cubeBlend(1);
  uiMenuLineDraw(upper,32+upper->w*.5f,32,cubeColor(95,106,120,opacity));
  uiMenuLineDraw(lower,32+lower->w*.5f,61,cubeColor(128,128,128,opacity));
  gsKit_set_primalpha(gsGlobal,blend,pabe);
  gsGlobal->PrimAlphaEnable=alpha;
}

void uiMenuRowFocusRepeat(LunaMenuFocus *focus,int selected,int repeated,int left,int top,
                         int width,int height,float opacity) {
  if(width<=0 || height<=0)return;
  float sx=640.f/gsGlobal->Width,sy=480.f/gsGlobal->Height;
  if(!uiMenuFocusDraw(focus,selected,repeated,(left+.5f*width)*sx,
                      (top+.5f*height)*sy,width*sx,height*sy,opacity))
    uiCubeSubmenuFocusDraw(left,top,left+width,top+height,opacity);
}

void uiMenuRowFocus(LunaMenuFocus *focus,int selected,int left,int top,
                    int width,int height,float opacity) {
  uiMenuRowFocusRepeat(focus,selected,uiCubeMenuRepeating(),left,top,width,height,opacity);
}

static int interfaceMenuDraw(const LunaCubePage *page,int selected,LunaCubePageFocus *focus,
                             float opacity) {
  if(page->count!=3 || (unsigned)selected>=3)return 0;
  const LunaMenuLine *title=uiMenuLine(0,lunaText(page->title),1,254);
  const LunaMenuLine *sample=uiMenuLine(1,lunaText("System Configuration"),1,254);
  const LunaMenuLine *enabled=uiMenuLine(2,lunaText("Memory Cards"),0,254);
  const LunaMenuLine *disabled=uiMenuLine(3,lunaText("Storage (disabled)"),0,254);
  const LunaMenuLine *section=uiMenuLine(4,lunaText(page->sectionTitle),0,254);
  if(!title || !section || !sample || !enabled || !disabled)return 0;
  const LunaMenuLine *names[3],*values[3];
  for(int i=0;i<3;i++) {
    names[i]=uiMenuLine(5+2*i,lunaText(page->label(page->context,i)),0,202);
    values[i]=uiMenuLine(6+2*i,lunaText(page->value(page->context,i)),0,218);
    if(!names[i] || !values[i])return 0;
  }
  // Keep the slider-like Left/Right value changes on a single focus target.
  const float first=139,pitch=34,left=54,right=486;
  const LunaMenuLine *item=names[selected];
  if(!uiMenuTextBind())return 0;
  gsKit_prim_sprite(gsGlobal,cubeSX(22),cubeSY(99),cubeSX(518),cubeSY(383),5,
                    glassPresetColor(5,13,34,(int)(48*opacity)));
  uiUndergroundPanelDraw(cubeSX(22),cubeSY(99),cubeSX(518),cubeSY(383),5,opacity);
  cubeBlend(1);
  // A neutral backdrop keeps the sample readable when the glass is bright.
  gsKit_prim_sprite(gsGlobal,cubeSX(40),cubeSY(247),cubeSX(500),cubeSY(366),5,
                    cubeColor(3,7,16,.84f*opacity));
  if(!uiMenuFocusDraw(&focus->menuFocus,selected,uiCubeMenuRepeating(),left+item->w*.5f,first+pitch*selected,
                      item->w,item->h,opacity) || !uiMenuTextBind())return 0;
  const uint64_t white=cubeColor(128,128,128,opacity);
  uiMenuLineDraw(section,32+section->w*.5f,32,cubeColor(95,106,120,opacity));
  uiMenuLineDraw(title,32+title->w*.5f,62,white);
  for(int i=0;i<3;i++) {
    float y=first+i*pitch;
    menuLabelDraw(names[i],left+names[i]->w*.5f,y,0,opacity);
    menuLabelDraw(values[i],right-values[i]->w*.5f,y,0,opacity);
  }
  uiMenuLineDraw(sample,270,272,white);
  menuLabelDraw(enabled,270,312,0,opacity);
  menuLabelDraw(disabled,270,340,1,opacity);
  return 1;
}
