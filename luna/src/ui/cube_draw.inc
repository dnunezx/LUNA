#include "cube_glass.inc"
#include "cube_crystal.inc"
#include "settings_focus.inc"
static MenuPromptTransition cubeFooterTransition;
static MenuPromptSnapshot cubeFooterDesired;
static int cubeFooterCollect;
void uiCubeSubmenuFooterDraw(const PromptBar *bar,float opacity) {
  if(cubeBackdropOnly)return;
  if(cubeFooterCollect) {
    cubeFooterDesired.count=bar->count>MENU_PROMPT_MAX?MENU_PROMPT_MAX:bar->count;
    cubeFooterDesired.hasNote=0;
    for(int i=0;i<cubeFooterDesired.count;i++) {
      snprintf(cubeFooterDesired.labels[i],sizeof(cubeFooterDesired.labels[i]),"%s",bar->items[i].label);
      cubeFooterDesired.items[i]=(ButtonPrompt){bar->items[i].icon,cubeFooterDesired.labels[i]};
    }
  } else drawMenuPromptBar(&cubeFooterTransition,(int)cubeSX(32),gsGlobal->Height-footerHeight+8,
      (int)cubeSX(608),gsGlobal->Height,7,FooterButtonColor,*bar,opacity);
}
static void cubeMenuTextScaled(int left,int top,int right,int z,float scale,uint64_t color,
                               const char *text,int rightAligned) {
  if(!text||right<=left)return;
  const char *shown=text;
  char fitted[512];
  size_t length=strcspn(text,"\n");
  if(text[length]||length>=sizeof(fitted)||getLineDrawWidth(text)*scale>right-left) {
    if(getLineDrawWidth("...")*scale>right-left)return;
    size_t limit=length<sizeof(fitted)-4?length:sizeof(fitted)-4;
    int low=0,high=(int)limit;
    size_t best=0;
    while(low<=high) {
      int middle=low+(high-low)/2;
      size_t cut=(size_t)middle;
      while(cut&&((unsigned char)text[cut]&0xc0)==0x80)cut--;
      memcpy(fitted,text,cut);memcpy(fitted+cut,"...",4);
      if(getLineDrawWidth(fitted)*scale<=right-left){best=cut;low=middle+1;}
      else high=middle-1;
    }
    memcpy(fitted,text,best);memcpy(fitted+best,"...",4);shown=fitted;
  }
  int x=rightAligned?right-(int)ceilf(getLineDrawWidth(shown)*scale):left;
  drawTextLineScaled(x,top,right,z,scale,color,shown);
}
void uiCubeMenuTextDraw(int left,int top,int right,int z,uint64_t color,
                        const char *text,int rightAligned) {
  cubeMenuTextScaled(left,top,right,z,1,color,text,rightAligned);
}
static void cubeMenuHelpDrawAt(int left,int right,int y,uint64_t color,const char *text) {
  if(!text||!text[0])return;
  // Keep help at native font resolution; two lines still end above the footer.
  const float scale=1;
  int step=(int)ceilf(getFontLineHeight()*scale);
  char line[512];
  const char *rest=text;
  size_t length=strlen(text),cut=0;
  for(size_t i=0;i<length&&i<sizeof(line)-1;i++) {
    if(text[i]!=' '&&text[i]!='\n')continue;
    memcpy(line,text,i);line[i]=0;
    if(getLineDrawWidth(line)*scale>right-left)break;
    cut=i;
    if(text[i]=='\n')break;
  }
  if(getLineDrawWidth(text)*scale>right-left||strchr(text,'\n')) {
    if(cut) {
      memcpy(line,text,cut);line[cut]=0;
      cubeMenuTextScaled(left,y,right,7,scale,color,line,0);
      rest=text+cut+1;while(*rest==' ')rest++;
      y+=step;
    }
  }
  cubeMenuTextScaled(left,y,right,7,scale,color,rest,0);
}

void uiCubeMenuHelpDraw(int left,int right,uint64_t color,const char *text) {
  // Match Game Options: clear the pane's bottom rim and reserve two help lines.
  cubeMenuHelpDrawAt(left,right,(int)cubeSY(398),color,text);
}

static void cubeText(float cx,float y,uint64_t color,const char *text) {
  /* Use the active LUNA font at its native size, just like List view. */
  drawText((int)cubeSX(cx)-getLineWidth(text)/2,(int)cubeSY(y),6,
      (int)cubeSX(635),0,color,text);
}
static uint64_t cubeTextFade(uint64_t color,float opacity) {
  unsigned alpha=(unsigned)((color>>24)&255);
  return (color&~(0xffULL<<24))|((uint64_t)(alpha*cubeClamp(opacity))<<24);
}
void uiCubeOptionsFooterDraw(const char *action,float opacity) {
  ButtonPrompt prompts[]={{ICON_CIRCLE,lunaText("Back")},{ICON_CROSS,lunaText(action)}};
  PromptBar bar={NULL,prompts,2};
  drawPromptBarTransition(20,gsGlobal->Height-footerHeight+8,gsGlobal->Width-20,gsGlobal->Height,
      8,FooterButtonColor,bar,bar,1,opacity);
}
void uiCubeOptionsFooterTransitionDraw(float libraryProgress,float pageProgress) {
  ButtonPrompt hub[]={{ICON_CIRCLE,lunaText("Back")},{ICON_CROSS,lunaText("Open")}};
  ButtonPrompt page[]={{ICON_CIRCLE,lunaText("Back")},{ICON_CROSS,lunaText("Change")}};
  PromptBar from=uiLibraryPrompts(1),to={NULL,hub,2};
  float progress=cubeClamp(libraryProgress);
  if(progress>=1) {
    from=to;to=(PromptBar){NULL,page,2};progress=pageProgress;
  }
  drawPromptBarTransition(20,gsGlobal->Height-footerHeight+8,gsGlobal->Width-20,gsGlobal->Height,
      8,FooterButtonColor,from,to,progress,1);
}
void uiCubeSubmenuFocusDraw(int left,int top,int right,int bottom,float opacity) {
  gsKit_prim_sprite(gsGlobal,left,top,right,bottom,6,
      glassPresetColor(47,100,132,(int)(70*opacity)));
  uint64_t accent=getGlassColorPreset()==GLASS_COLOR_BLACK?
      cubeColor(200,200,200,opacity*.75f):glassPresetColor(112,208,255,(int)(96*opacity));
  gsKit_prim_sprite(gsGlobal,left,top,left+2,bottom,7,accent);
}
static float cubeListVisibility(const CubeMenu *m,int row) {
  float slot=row-m->scroll;
  return cubeClamp(fminf(slot+1,m->itemCount-slot));
}
#include "settings_labels.inc"

static void cubePageFooter(const LunaCubePage *page,int selected,float opacity) {
  const char *description=page->description&&page->count>0?
      page->description(page->context,selected):page->status;
  uiCubeMenuHelpDraw((int)cubeSX(32),(int)cubeSX(608),cubeTextFade(HeaderTextColor,opacity),
                     lunaText(description));
  if(!page->libraryFooter) {
    ButtonPrompt prompts[]={{ICON_CROSS,lunaText(page->adjust?"Change":page->value?"Select":"Open")},
        {ICON_CIRCLE,lunaText("Back")}};
    uiCubeSubmenuFooterDraw(&(PromptBar){NULL,prompts,2},opacity);
  }
}

static const char *cubeRowText(const LunaCubePage *page,const char *text) {
  return page->browserLayout?text:lunaText(text);
}

void uiCubeSubmenuPageDraw(const LunaCubePage *page,int selected,
                          LunaCubePageFocus *focus,float opacity) {
  if(page->menuAccents)uiMenuTextPage(1);
  if(page->menuAccents && interfaceMenuDraw(page,selected,focus,opacity)) {
    cubePageFooter(page,selected,opacity);
    return;
  }
  int left=(int)cubeSX(32),right=(int)cubeSX(506),line=getFontLineHeight();
  int rowHeight=page->stackedValues?2*line:line;
  int step=rowHeight+line/3;
  int top=(int)cubeSY(127),bottom=(int)cubeSY(page->listBottom>0?page->listBottom:370);
  int tabTop=top;
  if(page->tabs && page->tabCount>0)top+=line+line/3+6;
  int capacity=1+(bottom-top-rowHeight)/step;
  int visible=uiMenuPanelRows(capacity);
  int previous=page->firstRow?*page->firstRow:(focus->selected<0?0:focus->first);
  int first=uiMenuFirstRow(previous,visible,selected,page->count);
  if(page->firstRow)*page->firstRow=first;
  int y=top+(selected-first)*step;
  uint64_t ink=cubeTextFade(HeaderTextColor,opacity);
  if(focus->selected<0)focus->menuFocus=(LunaMenuFocus){0};
  uiMenuPageTitle(page->sectionTitle,page->title,opacity);
  focus->selected=selected;
  focus->first=first;
  if(page->subtitle) {
    uiCubeMenuTextDraw(left,(int)cubeSY(74),right,7,ink,page->subtitle,0);
  }
  /* The expanded crystal supplies the pane's glass and rim. */
  gsKit_prim_sprite(gsGlobal,cubeSX(22),cubeSY(99),cubeSX(518),cubeSY(383),5,
      glassPresetColor(5,13,34,(int)(48*opacity)));
  uiUndergroundPanelDraw(cubeSX(22),cubeSY(99),cubeSX(518),cubeSY(383),5,opacity);
  if(page->tabs && page->tabCount>0) {
    const int gap=32,padding=8;
    int width=(page->tabCount-1)*gap;
    for(int tab=0;tab<page->tabCount;tab++)
      width+=uiMenuInkWidth(lunaText(page->tabs[tab]),right-left)+2*padding;
    int x=left+(right-left-width)/2;
    for(int tab=0;tab<page->tabCount;tab++) {
      const char *label=lunaText(page->tabs[tab]);
      int tabWidth=uiMenuInkWidth(label,right-left)+2*padding;
      int active=tab==page->selectedTab;
      // The core tab indicates the active backend. The moving glow belongs to the row.
      uiMenuInkDraw(x+padding,tabTop,x+tabWidth-padding,7,label,0,
                    active?LUNA_INK_LABEL:LUNA_INK_DISABLED,opacity);
      if(active)gsKit_prim_sprite(gsGlobal,x+padding,tabTop+line+1,x+tabWidth-padding,
                                  tabTop+line+3,7,menuInk(0,opacity));
      x+=tabWidth+gap;
    }
  }
  if(page->listRight>0)right=(int)cubeSX(page->listRight);
  int maxLabel=0,maxValue=0;
  if(!page->stackedValues&&page->value) {
    for(int row=first;row<page->count&&row<first+visible;row++) {
      const char *label=cubeRowText(page,page->label(page->context,row));
      const char *value=cubeRowText(page,page->value(page->context,row));
      if(page->listRight && !value)continue;
      int width=uiMenuInkWidth(label,right-left);
      if(width>maxLabel)maxLabel=width;
      width=uiMenuInkWidth(value,right-left);
      if(width>maxValue)maxValue=width;
    }
  }
  // Reserve a constant value column for the visible rows.
  int textLeft=left+4,textRight=right-18;
  int content=textRight-textLeft;
  int valueSpace=(int)fminf(maxValue,fmaxf(content/2,content-maxLabel-16));
  int valueLeft=textRight-valueSpace;
  int nameRight=valueSpace?valueLeft-16:textRight;
  uiListScrollbarDraw(&focus->scrollbar,right-6,top,top+(visible-1)*step+rowHeight,
                      page->count,first,visible,7,opacity);
  if(page->count>0) {
    const char *value=page->value?page->value(page->context,selected):NULL;
    int end=page->listRight&&!value?textRight:nameRight;
    int width=uiMenuInkWidth(cubeRowText(page,page->label(page->context,selected)),end-textLeft);
    int clipTop=page->tabCount?tabTop+line+4:(int)cubeSY(100);
    int clipBottom=page->listBottom?bottom:(int)cubeSY(383);
    gsKit_set_scissor(gsGlobal,GS_SETREG_SCISSOR((int)cubeSX(22),right-1,clipTop,clipBottom-1));
    uiMenuRowFocusRepeat(&focus->menuFocus,selected,focus->repeated || uiCubeMenuRepeating(),
                 textLeft,y,width,line,opacity);
    gsKit_set_scissor(gsGlobal,GS_SETREG_SCISSOR(0,gsGlobal->Width-1,0,gsGlobal->Height-1));
  }
  for(int row=first;row<page->count&&row<first+visible;row++) {
    const char *label=cubeRowText(page,page->label(page->context,row));
    const char *value=page->value?cubeRowText(page,page->value(page->context,row)):NULL;
    int rowY=top+(row-first)*step;
    int end=page->listRight&&!value?textRight:nameRight;
    int role=page->disabled && page->disabled(page->context,row)?LUNA_INK_DISABLED:LUNA_INK_LABEL;
    uiMenuInkDraw(textLeft,rowY,end,7,label,0,role,opacity);
    if(value && *value) {
      if(page->stackedValues)uiMenuInkDraw(textLeft+8,rowY+line,textRight,7,value,0,role,opacity);
      else uiMenuInkDraw(valueLeft,rowY,textRight,7,value,1,role,opacity);
    }
  }
  if(page->count==0)drawTextWindow(textLeft,top,textRight,top+line,7,ink,
                                  ALIGN_LEFT,lunaText("Nothing to show"));
  cubePageFooter(page,selected,opacity);
}
// Keep navigation readable if the optional line atlas cannot be allocated.
static void cubeHubTextFallback(const CubeMenu *m,const LunaCubeHub *hub,
                                int first,int past,float opacity,int confirming) {
  int cx=(int)cubeSX(176),limit=(int)cubeSX(254),height=getFontLineHeight();
  float origin=m->listTop+m->listLine*.5f;
  const char *title=lunaText(hub->title);
  int x=cx-uiMenuInkWidth(title,limit)/2;
  uiMenuInkDraw(x,(int)cubeSY(origin-42)-height/2,x+limit,6,title,0,LUNA_INK_HEADING,opacity);
  HubRowBounds bounds=hubRowsClip(m,origin);
  for(int row=first;row<past;row++) {
    const char *name=hub->literalLabels?hub->labels[row]:lunaText(hub->labels[row]);
    int width=uiMenuInkWidth(name,limit);
    int y=(int)cubeSY(origin+(row-m->scroll)*m->listStep)-height/2;
    x=cx-width/2;
    float fade=opacity*cubeListVisibility(m,row);
    if(row==m->selected)uiCubeSubmenuFocusDraw(x-6,y-1,x+width+6,y+height+1,fade);
    uiMenuInkDraw(x,y,x+limit,6,name,0,LUNA_INK_LABEL,fade);
  }
  hubRowsFinish(bounds);
  if(confirming && hub->confirmText) {
    const char *question=lunaText(hub->confirmText);
    x=cx-uiMenuInkWidth(question,limit)/2;
    uiMenuInkDraw(x,(int)cubeSY(399)-height/2,x+limit,6,question,0,LUNA_INK_HEADING,opacity);
  }
}
static void cubeSortScene(const CubeGlass *scene,int *order,int count) {
  for(int i=0;i<count;i++) {
    int j=i;
    while(j>0&&scene[order[j-1]].depth<scene[i].depth){order[j]=order[j-1];j--;}
    order[j]=i;
  }
}
static int cubeDraw(CubeMenu *m,const char *status,int confirming,const LunaCubeHub *hub,
                    const LunaCubeSubmenu *submenu,float dolly,CubeMenu *outgoing,
                    const CubeVec *wallpaperPose) {
  /* Compute the existing foreground pose once, before drawing the wallpaper.
   * Only PSBBN-Nexus consumes this pose; the crystal renderer uses the exact
   * same camera values and animation progress as before. */
  CubeVec camera={0,0,0};
  if(dolly>0) {
    // Track the moving parent crystal. Nexus stops 20 units from a 25-unit cube.
    CubeVec p=cubeRowPosition(m,m->selected,m->scroll);
    float stop=20*cubeMotionSide(m)/25;
    camera=(CubeVec){-p.x*dolly,p.y*dolly,(500+p.z-stop)*dolly};
  } else if(dolly<0) {
    // The child formation approaches from behind its normal camera position.
    camera.z=200*dolly;
  } else if(m->entering) {
    /* LUNA easing adaptation. The native two-manager blend is not yet
     * recovered; preserve its 1200/1440 ms camera/exit timing landmarks. */
    float t=cubeClamp(m->exit/1200),u=1-powf(1-t,3);
    camera=(CubeVec){m->cameraTarget.x*u,m->cameraTarget.y*u,m->cameraTarget.z*u};
  }
  gsKit_clear(gsGlobal,BGColor);gsKit_TexManager_nextFrame(gsGlobal);
  GSTEST savedTest=*gsGlobal->Test;uint64_t savedBlend=gsGlobal->PrimAlpha;
  int savedAlpha=gsGlobal->PrimAlphaEnable,savedPabe=gsGlobal->PABE;
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
  int sceneReady=1;
  if(hub->background)sceneReady=hub->background(hub->context,m->closing);
  else {
    if(uiNexusAtmosphereActive()) {
      const CubeVec pose=wallpaperPose?*wallpaperPose:camera;
      const float weight=1.2f;
      uiNexusAtmosphereMenu(-pose.x*weight/(640*25),pose.y*weight/(480*25),
          pose.z*weight/3000);
    }
    drawSharedLibraryBackground(uiNowMs());
    uiNexusAtmosphereMenu(0,0,0);
  }
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);gsKit_set_test(gsGlobal,GS_ATEST_OFF);
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal,GS_SETREG_ALPHA(0,1,0,1,0),0);
  float entry=cubeClamp(m->entry/500);
  float overall=entry*(m->entering?1-cubeClamp((m->exit-1140)/300):1-cubeClamp(m->exit/500));
  float text=overall*(m->entering?1-cubeClamp(m->exit/200):1);
  if(m->submenuOpen)text*=1-cubeSmooth(m->submenuAge/(CUBE_SUBMENU_MS*.6f));
  float logoOpacity=text;
  float submenuProgress=m->submenuOpen?m->submenuAge/CUBE_SUBMENU_MS:0;
  if(dolly>0) {
    text*=1-cubeSmooth((dolly-.06f)/.54f);
  } else if(dolly<0) {
    text*=cubeSmooth(1+dolly);
  }
  cubeSceneScale=1;
  cubeSceneOffsetX=cubeSceneOffsetY=0;
  // Rapid input can reach the next row before the first motion tick.
  int firstRow=(int)m->scroll,pastRow=(int)ceilf(m->scroll)+m->itemCount;
  if(m->selected<firstRow)firstRow=m->selected;
  if(m->selected>=pastRow)pastRow=m->selected+1;
  if(pastRow>hub->count)pastRow=hub->count;
  if(pastRow-firstRow>CUBE_DRAW_CAPACITY) {
    firstRow=m->firstRow;
    pastRow=firstRow+m->itemCount;
  }
  // Only the expanded portal is visible once the submenu finishes opening.
  if(submenuProgress>=1) {
    firstRow=m->selected;
    pastRow=firstRow+1;
  }
  int sceneCount=pastRow-firstRow;
  int portal=m->submenuOpen?m->selected-firstRow:-1;
  CubeGlass scene[CUBE_DRAW_CAPACITY];int order[CUBE_DRAW_CAPACITY];
  for(int i=0;i<sceneCount;i++) {
    int row=firstRow+i;
    float fade=overall;
    if(i!=portal)fade*=cubeListVisibility(m,row);
    if(m->submenuOpen&&row!=m->selected)fade*=1-cubeSmooth(submenuProgress);
    if(m->entering&&row!=m->selected)fade*=1-cubeClamp(m->exit/1000);
    if(dolly>0)fade*=row==m->selected?1-cubeSmooth((dolly-.68f)/.32f):1-cubeSmooth(dolly/.6f);
    else if(dolly<0)fade*=1-cubeSmooth(-dolly);
    cubeGlassBuild(&scene[i],row,m,camera,fade);
  }
  cubeSortScene(scene,order,sceneCount);
  int focus=m->selected-firstRow;
  /* Hand the expanding crystal back to the full-size glass pane by the
   * existing text reveal. Other rows keep their material as they fade. */
  float pane=cubeSmooth(submenuProgress/.28f);
  crystalHub=1;
  int crystal=submenuProgress<1 && (!m->submenuOpen || (portal>=0 && portal<sceneCount)) &&
      crystalDrawScene(scene,order,sceneCount,camera,focus,pane);
  crystalHub=0;
  if(!crystal) {
    for(int i=0;i<sceneCount;i++) {
      if(order[i]==portal)continue;
      cubeGlassDraw(&scene[order[i]],camera);
    }
  }
  if(m->submenuOpen && (!crystal || pane>0)) {
    // A quick open can select a crystal before it enters the scrolling window.
    if(portal<0||portal>=sceneCount) {
      portal=0;
      cubeGlassBuild(&scene[portal],m->selected,m,camera,overall);
    }
    // The crystal pass owns the cube material. The revealed panel uses
    // neutral glass under the interface palette, even in the fallback path.
    if(crystal)scene[portal].fade*=pane;
    if(crystal || pane>=1)scene[portal].style=NULL;
    else scene[portal].paneMix=pane;
    cubeGlassDraw(&scene[portal],camera);
  }
  cubeRestoreGlassState();
  if(!cubePageSceneOnly) {
  // The outgoing scrollbar finishes its own fade across the camera handoff.
  if(outgoing)nexusHubScrollbarDraw(outgoing,1);
  else nexusHubScrollbarDraw(m,m->submenuOpen || m->closing || dolly>0 ? text : 1);
  // Keep the original left inset on CRTs as the header grows to the right.
  float logoLeft=hub->settingsLayout?25:fmaxf(17,21+m->contentOffsetX);
  int themed=hub->logo==CUBE_LOGO_DEFAULT || hub->logo==CUBE_LOGO_SETTINGS_THEMED;
  drawSettingsLunaLogo(cubeSX(logoLeft),cubeSY(hub->settingsLayout?32:20),6,
                       cubeColor(185,210,235,logoOpacity),themed);
  if(text>0 && !hubLabelsDraw(m,hub,firstRow,pastRow,text,confirming))
    cubeHubTextFallback(m,hub,firstRow,pastRow,text,confirming);
  if(status)cubeText(320+m->contentOffsetX,53,cubeColor(215,229,244,text),status);
  if(hub->subtitle && (!hub->drawSubtitle ||
      !hub->drawSubtitle(hub->context,cubeSX(168),cubeSY(44),cubeSX(472),cubeSY(124),text)))
    drawTextWindow((int)cubeSX(25),(int)cubeSY(65),(int)cubeSX(615),
      (int)cubeSY(112),6,cubeColor(215,229,244,text),ALIGN_HCENTER,hub->subtitle);
  ButtonPrompt prompts[]={{ICON_CROSS,lunaText("Open")},
      {ICON_CIRCLE,lunaText("Back")}};
  ButtonPrompt confirm[]={{ICON_CROSS,lunaText("Confirm")},{ICON_CIRCLE,lunaText("Cancel")}};
  if(text>0 && !confirming && hub->description) {
    const char *description=hub->description(hub->context,m->selected);
    uiCubeMenuHelpDraw((int)cubeSX(32),(int)cubeSX(608),cubeColor(190,211,232,text),lunaText(description));
  }
  cubeFooterCollect=!hub->libraryFooter&&!cubeBackdropOnly;
  if(cubeFooterCollect) {
    if(hub->footer)hub->footer(hub->context,overall);
    else uiCubeSubmenuFooterDraw(&(PromptBar){NULL,confirming?confirm:prompts,2},overall);
  }
  if(m->submenuOpen&&submenu) {
    float opacity=cubeSmooth((m->submenuAge/CUBE_SUBMENU_MS-.28f)/.72f);
    if(opacity>0)submenu->draw(submenu->context,opacity);
  }
  if(cubeFooterCollect)drawMenuPromptBar(&cubeFooterTransition,(int)cubeSX(32),gsGlobal->Height-footerHeight+8,
      (int)cubeSX(608),gsGlobal->Height,7,FooterButtonColor,
      (PromptBar){NULL,cubeFooterDesired.items,cubeFooterDesired.count},overall);
  cubeFooterCollect=0;
  // One footer owns the whole handoff, independent of the scene's text fades.
  if(hub->libraryFooter && !cubeBackdropOnly) {
    float pageProgress=cubeSmooth((submenuProgress-.28f)/.72f);
    if(hub->footer)hub->footer(hub->context,pageProgress);
    else uiCubeOptionsFooterTransitionDraw(overall,pageProgress);
  }
  }
  cubeSceneScale=1;cubeSceneOffsetX=cubeSceneOffsetY=0;
  gsKit_set_primalpha(gsGlobal,savedBlend,savedPabe);gsGlobal->PrimAlphaEnable=savedAlpha;
  *gsGlobal->Test=savedTest;gsKit_set_test(gsGlobal,GS_ZTEST_ON);
  return sceneReady;
}
