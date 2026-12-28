// Device selection, virtual card picker and card options share the same
// two-column scene. Only the settings entry is drawn by the parent cube loop.
#include "ui/underground.h"

typedef struct {
  int platform,formatted,saves;
  unsigned freeKB;
} VmcSlot;

// libmc retains these addresses until mcSync reports completion.
typedef struct {
  int active,port,type,space,formatted,saves;
} VmcProbe;

typedef struct {
  int selected,nextPort,filter;
  int first[3];
  LunaMenuFocus focus;
  uint32_t moved,lastProbe;
  VmcSlot slots[2];
  VmcProbe probe;
  SavePhysicalCount *count;
  int countPort,pendingAction,returnButtons;
  char lastPath[256];
} VmcEditor;

static float vmcEase(uint32_t elapsed,unsigned duration) {
  elapsed=lunaAnimationElapsed(LUNA_ANIM_DIALOG,elapsed);
  if(elapsed>=duration)return 1;
  float t=elapsed/(float)duration;
  return t*t*(3-2*t);
}

static float vmcCardYaw(uint32_t now) {
  return 0.26f*sinf(lunaAnimationNow(LUNA_ANIM_CLOCK_EFFECT,now)*0.00165f);
}

static int vmcPreviewHeight(void) {
  int height=gsGlobal->Height-footerHeight-58-130;
  return height>220?220:height;
}

static int vmcMidY(void) {
  return (gsGlobal->Height-footerHeight+58)/2;
}

// Draw over the settings transition on entry, or start a standalone frame
// for the nested picker. The caller owns presentation and the footer.
static void vmcScene(const char *title,float opacity,int nested) {
  int mid=vmcMidY(),h=vmcPreviewHeight(),width=gsGlobal->Width;
  int bottom=gsGlobal->Height-footerHeight;
  if(nested) {
    saveGlassSheet(20,mid-134,316,mid+134);
    saveMenuLogo(opacity);
    uiMenuInkDraw(32,50*gsGlobal->Height/480,308,7,lunaText(title),0,LUNA_INK_HEADING,opacity);
  } else {
    // The parent has already rendered the live background and left pane.
    gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
    gsKit_set_test(gsGlobal,GS_ATEST_ON);
    gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
    gsKit_set_primalpha(gsGlobal,GS_SETREG_ALPHA(0,1,0,1,0),0);
    saveGridBox(0,0,width,bottom,saveGlassFade(glassPresetColor(2,7,22,56),opacity));
    float top=99*gsGlobal->Height/480.0f,base=383*gsGlobal->Height/480.0f;
    gsKit_prim_sprite(gsGlobal,22,top,314,base,2,glassPresetColor(5,13,34,(int)(48*opacity)));
    uiUndergroundPanelDraw(22,top,314,base,2,opacity);

    uiMenuPageTitle("System Configuration",title,opacity);
  }
  saveGlassStage(width*.745f,mid-9,h,opacity);
  int fade=mid+h/2-8;
  uint64_t clear=glassPresetColor(3,8,21,0);
  uint64_t dark=saveGlassFade(glassPresetColor(3,8,21,82),opacity);
  gsKit_prim_quad_gouraud(gsGlobal,330,fade,width-24,fade,330,bottom,width-24,bottom,
                         2,clear,clear,dark,dark);
}

static void vmcPresent(const ButtonPrompt *buttons,int count) {
  drawBrowserPageFooter((PromptBar){NULL,buttons,count});
  presentBrowserFrame();
}

static void vmcHighlight(BrowserSelector *list,int row,int y,const char *name,int extent) {
  fileMenuClip(22,vmcMidY()-extent,314,vmcMidY()+extent);
  fileMenuFocus(list,row,36,y,300,name);
  fileMenuUnclip();
}

static void vmcCaption(int y,const char *text,float opacity,int bright) {
  uint64_t ink=bright?ColorSelectedText:HeaderTextColor;
  saveMenuText(gsGlobal->Width/2+10,gsGlobal->Width-24,y,text,
               saveGlassFade(ink,opacity));
}

static void vmcSpaceLine(char *out,size_t cap,int platform,int saves,unsigned freeKB) {
  char space[64];
  if(platform==LUNA_VMC_PS1)
    snprintf(space,sizeof(space),lunaText("%u of 15 blocks free"),freeKB/8);
  else snprintf(space,sizeof(space),lunaText("%u KB free"),freeKB);
  if(saves<0)snprintf(out,cap,"%s",space);
  else snprintf(out,cap,lunaText(saves==1?"%d save   /   %s":"%d saves   /   %s"),saves,space);
}

static const char *vmcPlatformName(int platform) {
  return lunaText(platform==LUNA_VMC_PS1?"PlayStation":"PlayStation 2");
}

static void vmcPreview(int platform,int isVirtual,const char *title,const char *info,
                       const char *extra,float opacity,float reveal) {
  int h=vmcPreviewHeight(),mid=vmcMidY()-9;
  vmcCaption(mid-h/2-35,title,opacity,1);
  vmcDrawCard(gsGlobal->Width*.745f+22*(1-reveal),mid,h,platform,isVirtual,
              vmcCardYaw(uiNowMs()),(int)(opacity*reveal*128));
  int y=mid+h/2+12,left=gsGlobal->Width/2+10,right=gsGlobal->Width-24;
  if(!extra && getLineDrawWidth(info)>right-left)
    drawFileManagerWrapped(info,left,y,right,2,saveGlassFade(HeaderTextColor,opacity));
  else vmcCaption(y,info,opacity,0);
  if(extra)vmcCaption(y+getFontLineHeight(),extra,opacity,0);
}

static int vmcOptionsPage(int platform,const char *path,const char *error,
                          const char *const *actions,int selected) {
  const char *file=strrchr(path,'/');
  const ButtonPrompt buttons[]={{ICON_CIRCLE,lunaText("Back")},{ICON_CROSS,lunaText("Select")}};
  int step=getFontLineHeight()+10;
  int top=vmcMidY()-3*step-getFontLineHeight()/2;
  BrowserSelector list={.selected=-1};
  fileMenuResume(&list);
  for(;;) {
    vmcScene("Card Options",1,1);
    vmcHighlight(&list,selected,top+selected*step,lunaText(actions[selected]),132);
    for(int i=0;i<7;i++)uiMenuInkDraw(36,top+i*step,300,7,lunaText(actions[i]),0,LUNA_INK_LABEL,1);
    vmcPreview(platform,1,file?file+1:path,vmcPlatformName(platform),
               error?lunaText("Check card before use"):NULL,1,1);
    vmcPresent(buttons,2);
    int input=vmcListInput(&list,&selected,7);
    if(input&(PAD_CIRCLE|PAD_TRIANGLE))return -1;
    if(input&PAD_CROSS)return selected;
  }
}

// Keep creation available both from the entry page and during a copy to a
// new virtual card. The final name and confirmation use the existing writer.
static int vmcNewCard(int platform,SaveCard *out) {
  if(!platform) {
#ifdef LUNA_ENABLE_PSXCORE
    int selected=0;
    BrowserSelector list={.selected=-1};
    fileMenuResume(&list);
    for(;;) {
      int y=vmcMidY()-31;
      vmcScene("Create Card",1,1);
      vmcHighlight(&list,selected,y+selected*40,vmcPlatformName(selected+1),132);
      for(int i=0;i<2;i++)uiMenuInkDraw(36,y+i*40,300,7,vmcPlatformName(i+1),0,LUNA_INK_LABEL,1);
      vmcPreview(selected+1,1,vmcPlatformName(selected+1),selected?"8 MB":"128 KB",NULL,1,1);
      vmcPresent((ButtonPrompt[]){{ICON_CIRCLE,lunaText("Back")},{ICON_CROSS,lunaText("Select")}},2);
      int input=vmcListInput(&list,&selected,2);
      if(input&PAD_CIRCLE)return 0;
      if(input&PAD_CROSS){platform=selected+1;break;}
    }
#else
    platform=LUNA_VMC_PS2;
#endif
  }
  BrowserRoot *roots=calloc(BROWSER_MAX_ROOTS,sizeof(*roots));
  if(!roots)return 0;
  int count=vmcCollectRoots(platform,roots),selected=0;
  if(!count){free(roots);ps1Message(vmcNoStorageHelp());return 0;}
  if(count>1) {
    const char *labels[BROWSER_MAX_ROOTS];
    for(int i=0;i<count;i++)labels[i]=roots[i].label;
    selected=ps1Action("Create Card",vmcPlatformName(platform),"Choose a drive",labels,count,0);
  }
  char directory[256];
  int ready=selected>=0 && vmcStorageDirectory(platform,roots[selected].path,directory);
  free(roots);
  if(selected<0)return 0;
  if(!ready){ps1Message("Cannot open the memory card folder.");return 0;}
  out->platform=platform;
  out->port=-1;
  return vmcCreateNamedFor(platform,directory,out->path,1);
}

// Fade the outgoing front card while the stack moves along the depth axis.
// The two ends wrap only when changing selection, never duplicating idle cards.
static void vmcStack(VmcCatalog *catalog,int selected,int direction,float t) {
  int count=catalog->count;
  int layers=count<4?count:4;
  int first=selected-(direction>0 && t<1);
  int last=first+layers-1;
  if(t<1 && direction)last++;
  for(int n=last;n>=first;n--) {
    float depth=n-selected+direction*(1-t);
    float alpha=depth<0?1+depth:fminf(1,layers-depth);
    if(alpha<=0 || depth>3.99f)continue;
    VmcItem *item=vmcCatalogAt(catalog,(n+count)%count);
    if(!item)continue;
    float d=fmaxf(0,depth),scale=1/(1+d*.40f);
    float x=gsGlobal->Width*(.755f-.36f*(1-scale)+.14f*fmaxf(-depth,0));
    float yaw=vmcCardYaw(uiNowMs())*scale-.12f*d;
    vmcDrawCard(x,vmcMidY()-9,vmcPreviewHeight()*scale,item->card.platform,1,
                yaw,(int)(128*alpha*scale));
  }
}

static void vmcPickerDraw(VmcCatalog *catalog,int selected,int filter,int direction,
                          float t,int destination,BrowserSelector *list) {
  int count=catalog->count;
  int h=vmcPreviewHeight(),mid=vmcMidY();
  int step=36,first=uiMenuFirstRow(list->first,5,selected,count);
  list->first=first;
  int top=mid-step*2-getFontLineHeight()/2;
  VmcItem *item=vmcCatalogAt(catalog,selected);
  vmcScene(destination?"Copy to virtual card":"Virtual Cards",1,1);
  int left=40,right=296,filterY=mid-118;
  uint64_t seam=glassLightColor(151,207,244,36);
  saveGridBox(left,mid-92,right-left,1,seam);
  saveGridBox(left,mid+92,right-left,1,seam);
  const char *category=filter?vmcPlatformName(filter):lunaText("All cards");
#ifdef LUNA_ENABLE_PSXCORE
  if(!destination) {
    saveMenuChoice(left+24,right-24,filterY,category);
    drawIcon(left,filterY,5,ColorSelectedText,ICON_L1);
    drawIcon(right-getIconWidth(ICON_R1),filterY,5,ColorSelectedText,ICON_R1);
  } else
#endif
    fileMenuHeading(left+24,filterY,right-24,category);
  uiListScrollbarDraw(&list->pageFocus.scrollbar,304,top,top+4*step+getFontLineHeight(),
                      count,first,5,6,1);
  if(item) {
    vmcHighlight(list,selected,top+(selected-first)*step,item->name,91);
    for(int i=first;i<count && i<first+5;i++) {
      VmcItem *row=vmcCatalogAt(catalog,i);
      uiMenuInkDraw(36,top+(i-first)*step,300,7,row->name,0,LUNA_INK_LABEL,1);
    }
    vmcStack(catalog,selected,direction,t);
    char detail[120],space[128],position[48];
    snprintf(position,sizeof(position),"%d / %d%s",selected+1,count,catalog->truncated?"+":"");
    saveMenuText(left,right,mid+101,position,HeaderTextColor);
    snprintf(detail,sizeof(detail),"%s   /   %s",
             item->card.platform==LUNA_VMC_PS1?"PS1":"PS2",item->drive);
    vmcCaption(mid-9-h/2-35,item->name,1,1);
    vmcCaption(mid+3+h/2,detail,1,0);
    if(item->recovery)snprintf(space,sizeof(space),"%s",lunaText("Recovery available"));
    else if(!item->checked)snprintf(space,sizeof(space),"%s",lunaText("Reading card..."));
    else if(item->error)snprintf(space,sizeof(space),"%s",lunaText("Card unavailable"));
    else vmcSpaceLine(space,sizeof(space),item->card.platform,item->saves,item->freeKB);
    vmcCaption(mid+3+h/2+getFontLineHeight(),space,1,0);
  } else {
    vmcHighlight(list,0,mid-10,lunaText("Create Card"),91);
    uiMenuInkDraw(36,mid-10,300,7,lunaText("Create Card"),0,LUNA_INK_LABEL,1);
    vmcPreview(filter?filter:LUNA_VMC_PS2,1,lunaText("Create Card"),
               lunaText(destination?"No matching destinations":"No cards found"),NULL,1,1);
  }
  ButtonPrompt buttons[5]={{ICON_CIRCLE,lunaText("Back")},
       {ICON_CROSS,lunaText(!item?"Create":destination?"Select":"Open")}};
  int buttonCount=2;
  if(item && !destination)buttons[buttonCount++]=(ButtonPrompt){ICON_TRIANGLE,lunaText("Options")};
  if(item)buttons[buttonCount++]=(ButtonPrompt){ICON_SQUARE,lunaText("Create")};
  buttons[buttonCount++]=(ButtonPrompt){ICON_SELECT,lunaText("Folders")};
  vmcPresent(buttons,buttonCount);
}

// Folder access remains available for nonstandard names and very large drives.
static int vmcFolders(int platform,SaveCard *destination) {
  if(!platform) {
#ifdef LUNA_ENABLE_PSXCORE
    int row=ps1Action("Virtual Cards","","Choose a console.",
        (const char *const[]){"PlayStation","PlayStation 2"},2,1);
    if(row<0)return 0;
    platform=row?LUNA_VMC_PS2:LUNA_VMC_PS1;
#else
    platform=LUNA_VMC_PS2;
#endif
  }
  BrowserRoot *roots=calloc(BROWSER_MAX_ROOTS,sizeof(*roots));
  if(!roots)return 0;
  int count=vmcCollectRoots(platform,roots),selected=0;
  if(!count){free(roots);ps1Message(vmcNoStorageHelp());return 0;}
  if(count>1) {
    const char *labels[BROWSER_MAX_ROOTS];
    for(int i=0;i<count;i++)labels[i]=roots[i].label;
    selected=ps1Action("Virtual Cards",vmcPlatformName(platform),"Choose a drive",labels,count,0);
  }
  int result=selected>=0 && vmcBrowseCards(platform,roots[selected].path,NULL,NULL,destination);
  free(roots);
  return result;
}

static int vmcFindSelection(VmcCatalog *catalog,const char *path) {
  for(int i=0;i<catalog->count;i++)
    if(!strcasecmp(vmcCatalogAt(catalog,i)->card.path,path))return i;
  return 0;
}

static int vmcPicker(VmcEditor *editor,const SaveCard *from,SaveCard *to) {
  int filter=from?from->platform:editor->filter;
#ifdef LUNA_ENABLE_PSXCORE
  int rows[3]={-1,-1,-1};
#endif
  for(;;) {
    vmcScene(from?"Copy to virtual card":"Virtual Cards",1,1);
    saveMenuText(34,302,vmcMidY()-10,lunaText("Finding virtual cards..."),HeaderTextColor);
    vmcPresent(NULL,0);
    VmcCatalog *catalog=vmcCatalogOpen(from);
    if(!catalog){ps1Message("Not enough memory to browse saves.");return 0;}
    vmcCatalogFilter(catalog,filter);
    int selected=vmcFindSelection(catalog,editor->lastPath),direction=0;
    uint32_t moved=uiNowMs();
    int horizontal=0;
    uint32_t repeatAt=0;
    BrowserSelector list={.selected=-1,.first=editor->first[filter]};
    fileMenuResume(&list);
    for(;;) {
      uint32_t now=uiNowMs();
      VmcItem *item=vmcCatalogAt(catalog,selected);
      float progress=vmcEase(now-moved,240);
      vmcPickerDraw(catalog,selected,filter,direction,progress,from!=NULL,&list);
      editor->first[filter]=list.first;
      int input=fileMenuInput(&list);
      // The card stack retains its own Left/Right repeat clock.
      int side=list.held&(PAD_LEFT|PAD_RIGHT);
      if(!side || side==(PAD_LEFT|PAD_RIGHT) || (list.held&(PAD_UP|PAD_DOWN)) ||
          (input&~side))horizontal=0;
      else if(input&side){horizontal=side;repeatAt=now+380;}
      else if(horizontal==side && (int32_t)(now-repeatAt)>=0) {
        input|=side;
        list.repeated=side;
        repeatAt=now+150;
      }
      if(input&PAD_CIRCLE) {
        if(item)strcpy(editor->lastPath,item->card.path);
        editor->filter=filter;
        free(catalog);return 0;
      }
#ifdef LUNA_ENABLE_PSXCORE
      if(!from && (input&(PAD_L1|PAD_R1))) {
        if(item)strcpy(editor->lastPath,item->card.path);
        rows[filter]=selected;
        filter=(filter+((input&PAD_R1)?1:2))%3;
        vmcCatalogFilter(catalog,filter);
        selected=rows[filter]<0?vmcFindSelection(catalog,editor->lastPath):
            fileMenuMove(rows[filter],catalog->count,0);
        list=(BrowserSelector){.selected=-1,.first=editor->first[filter]};
        fileMenuResume(&list);
        moved=now;direction=0;continue;
      }
#endif
      if(input&(PAD_UP|PAD_DOWN|PAD_LEFT|PAD_RIGHT)) {
        int next=fileMenuMove(selected,catalog->count,input&(PAD_UP|PAD_LEFT)?-1:1);
        if(next!=selected) {
          direction=next-selected;
          selected=next;
          moved=now;
        }
        continue;
      }
      if(input&PAD_SELECT) {
        if(item)strcpy(editor->lastPath,item->card.path);
        free(catalog);
        if(vmcFolders(filter,to) && to)return 1;
        break;
      }
      if((input&PAD_SQUARE) || (!item && (input&PAD_CROSS))) {
        SaveCard created={0};
        if(!vmcNewCard(filter,&created)){fileMenuResume(&list);continue;}
        free(catalog);
        if(to){*to=created;return 1;}
        strcpy(editor->lastPath,created.path);
        break;
      }
      if(!item)continue;
      if(!from && (input&PAD_TRIANGLE)) {
        strcpy(editor->lastPath,item->card.path);
        int platform=item->card.platform;
        free(catalog);
        vmcCardActions(platform,editor->lastPath,NULL,NULL,1);
        break;
      }
      if(input&PAD_CROSS) {
        const char *error=lunaVmcReady(item->card.path,item->card.platform);
        if(error){ps1Message(error);fileMenuResume(&list);continue;}
        if(to){*to=item->card;free(catalog);return 1;}
        strcpy(editor->lastPath,item->card.path);
        SaveCard card=item->card;
        free(catalog);
        browseCardSaves(&card);
        break;
      }
      if(!item->checked && !item->recovery && now-moved>=300)vmcCatalogStats(item);
    }
  }
}

// A new insertion (-1) invalidates cached details even at identical free space.
static int vmcApplyProbe(VmcSlot *slot,const VmcProbe *p,int result) {
  int platform=p->type==MC_TYPE_PSX?LUNA_VMC_PS1:p->type==MC_TYPE_PS2?LUNA_VMC_PS2:0;
  if(result<-2)platform=0;
  unsigned freeKB=p->space>0?(unsigned)p->space*(platform==LUNA_VMC_PS1?8:1):0;
  int ready=platform && result>=-1 && p->formatted && p->space>=0;
  if(result || slot->platform!=platform || slot->formatted!=ready || slot->freeKB!=freeKB) {
    *slot=(VmcSlot){platform,ready,-1,freeKB};
    return 1;
  }
  if(ready && p->saves>=0)slot->saves=p->saves;
  return 0;
}

// Entry, explicit open and destination checks still require a fresh answer.
static void vmcProbeSlot(VmcEditor *editor,int port) {
  VmcProbe p={.space=-1,.saves=-1};
  int result;
  if(mcGetInfo(port,0,&p.type,&p.space,&p.formatted) || mcSync(MC_WAIT,NULL,&result)!=1)
    result=-100;
  vmcApplyProbe(&editor->slots[port],&p,result);
}

static void vmcFinishProbe(VmcEditor *e,int result) {
  VmcProbe *p=&e->probe;
  p->active=0;
  // A scan can coexist with a probe only while paused between folders.
  if(vmcApplyProbe(&e->slots[p->port],p,result) && e->count && e->countPort==p->port)
    savePhysicalCountStep(&e->count,0,1);
}

static void vmcStartProbe(VmcEditor *e,int port,int saves) {
  VmcProbe *p=&e->probe;
  *p=(VmcProbe){.port=port,.space=-1,.saves=saves};
  p->active=mcGetInfo(port,0,&p->type,&p->space,&p->formatted)==0;
  if(!p->active)vmcFinishProbe(e,-100);
}

// One libmc command at a time. Open/Back keep rendering until the outstanding
// command (and any required close) finishes, then take ownership of the card.
static void vmcUpdateSlots(VmcEditor *e,uint32_t now) {
  VmcProbe *p=&e->probe;
  if(p->active) {
    int result;
    int done=mcSync(MC_NOWAIT,NULL,&result);
    if(!done)return;
    vmcFinishProbe(e,done==1?result:-100);
    // A slow response must not immediately start another overdue check.
    if(p->saves<0 && now-e->lastProbe>=750)e->lastProbe=now;
  }
  int due=now-e->lastProbe>=750;
  if(e->count) {
    int port=e->countPort;
    int cancel=e->pendingAction || e->selected!=port;
    int saves=savePhysicalCountStep(&e->count,due,cancel);
    if(saves==SAVE_COUNT_PENDING)return;
    if(saves>=0) {
      // Publish only if the same card survived the entire scan.
      vmcStartProbe(e,port,saves);
      return;
    }
    if(saves==SAVE_COUNT_ERROR && !cancel)e->slots[port].saves=-2;
  }
  if(e->pendingAction)return;
  if(due) {
    vmcStartProbe(e,e->nextPort,-1);
    e->nextPort^=1;
    e->lastProbe=now;
  } else if(e->selected<2 && now-e->moved>400) {
    VmcSlot *slot=&e->slots[e->selected];
    if(slot->formatted && slot->saves==-1) {
      e->countPort=e->selected;
      e->count=savePhysicalCountStart(e->countPort,slot->platform);
      if(!e->count)slot->saves=-2;
    }
  }
}

static void vmcSubmenuBegin(void *context) {
  VmcEditor *editor=context;
  mcInit(MC_TYPE_MC);
  vmcProbeSlot(editor,0);
  vmcProbeSlot(editor,1);
  if(editor->selected<2 && !editor->slots[editor->selected].platform)
    editor->selected=editor->slots[1].platform?1:editor->slots[0].platform?0:2;
  editor->focus=(LunaMenuFocus){0};
  editor->moved=editor->lastProbe=uiNowMs();
}

static const char *vmcDeviceLabel(int index) {
  static const char *const labels[]={"Memory Card 1","Memory Card 2","Virtual Cards","Create Card"};
  return lunaText(labels[index]);
}

static int vmcPickDestination(const SaveCard *from,SaveCard *to) {
  VmcEditor picker={0};
  if(from->port>=0)return vmcPicker(&picker,from,to);

  // Keep the slot mapping stable while choosing. A separate strict check
  // rejects card changes before confirmation and again before writing.
  mcInit(MC_TYPE_MC);
  int devices[3]={2},count=1; // Virtual Cards, then matching physical slots.
  for(int port=0;port<2;port++) {
    vmcProbeSlot(&picker,port);
    const VmcSlot *slot=&picker.slots[port];
    if(slot->formatted && slot->platform==from->platform)devices[count++]=port;
  }
  if(count==1)return vmcPicker(&picker,from,to);

  BrowserSelector list={.selected=-1};
  int selected=0,step=38,top=vmcMidY()-step*(count-1)/2-getFontLineHeight()/2;
  fileMenuResume(&list);
  for(;;) {
    int device=devices[selected];
    vmcScene("Copy save",1,1);
    vmcHighlight(&list,selected,top+selected*step,vmcDeviceLabel(device),132);
    for(int i=0;i<count;i++)
      uiMenuInkDraw(36,top+i*step,300,7,vmcDeviceLabel(devices[i]),0,LUNA_INK_LABEL,1);
    char space[80];
    if(device<2)vmcSpaceLine(space,sizeof(space),from->platform,-1,picker.slots[device].freeKB);
    vmcPreview(from->platform,device==2,vmcDeviceLabel(device),vmcPlatformName(from->platform),
               device<2?space:NULL,1,1);
    vmcPresent((ButtonPrompt[]){{ICON_CIRCLE,lunaText("Back")},{ICON_CROSS,lunaText("Select")}},2);
    int input=vmcListInput(&list,&selected,count);
    if(input&(PAD_CIRCLE|PAD_TRIANGLE))return 0;
    if(!(input&PAD_CROSS))continue;
    if(device<2) {
      *to=(SaveCard){.platform=from->platform,.port=device};
      return 1;
    }
    if(vmcPicker(&picker,from,to))return 1;
    fileMenuResume(&list);
  }
}

static void vmcSubmenuDraw(void *context,float opacity) {
  VmcEditor *e=context;
  int s=e->selected,mid=vmcMidY(),step=38,top=mid-step*3/2-getFontLineHeight()/2;
  uint32_t now=uiNowMs();
  float reveal=vmcEase(now-e->moved,350);
  vmcScene("Memory Card",opacity,0);
  int width=uiMenuInkWidth(vmcDeviceLabel(s),300-36);
  gsKit_set_scissor(gsGlobal,GS_SETREG_SCISSOR(22,313,99*gsGlobal->Height/480,383*gsGlobal->Height/480-1));
  uiMenuRowFocus(&e->focus,s,36,top+s*step,width,getFontLineHeight(),opacity);
  gsKit_set_scissor(gsGlobal,GS_SETREG_SCISSOR(0,gsGlobal->Width-1,0,gsGlobal->Height-1));
  for(int i=0;i<4;i++) {
    int available=i>=2 || e->slots[i].formatted;
    uiMenuInkDraw(36,top+i*step,300,7,vmcDeviceLabel(i),0,
                  available?LUNA_INK_LABEL:LUNA_INK_DISABLED,opacity);
  }
  int enabled=1;
  if(s<2) {
    const VmcSlot *slot=&e->slots[s];
    enabled=slot->formatted;
    if(!slot->platform)vmcCaption(mid-10,lunaText("Memory Card not found."),opacity,0);
    else {
      char details[100];
      vmcSpaceLine(details,sizeof(details),slot->platform,slot->saves,slot->freeKB);
      vmcPreview(slot->platform,0,vmcPlatformName(slot->platform),
          enabled?details:lunaText(slot->platform==LUNA_VMC_PS1?
              "Cannot read card. Reinsert when idle.":"This memory card is not formatted."),
          NULL,opacity,reveal);
    }
  } else if(s==2) {
    float yaw=vmcCardYaw(now);
    int h=vmcPreviewHeight();
    vmcDrawCard(gsGlobal->Width*.585f,mid-9,h*.57f,LUNA_VMC_PS2,1,yaw-.28f,opacity*reveal*58);
#ifdef LUNA_ENABLE_PSXCORE
    vmcDrawCard(gsGlobal->Width*.65f,mid-9,h*.75f,LUNA_VMC_PS1,1,yaw-.15f,opacity*reveal*84);
#endif
    vmcPreview(LUNA_VMC_PS2,1,lunaText("Virtual Memory Cards"),
               lunaText("Browse saved games"),NULL,opacity,reveal);
  } else {
    vmcPreview(LUNA_VMC_PS2,1,lunaText("Create Card"),lunaText("New virtual memory card"),
               NULL,opacity,reveal);
  }
  ButtonPrompt buttons[]={{ICON_CIRCLE,lunaText("Back")},
      {ICON_CROSS,lunaText(s==3?"Create":"Open")}};
  uiCubeSubmenuFooterDraw(&(PromptBar){NULL,buttons,enabled?2:1},opacity);
}

static int vmcSubmenuInput(void *context,int input) {
  VmcEditor *e=context;
  uint32_t now=uiNowMs();
  input&=~e->returnButtons;
  e->returnButtons=0;
  if(input&PAD_CIRCLE)e->pendingAction=PAD_CIRCLE;
  if(!e->pendingAction && (input&(PAD_UP|PAD_DOWN))) {
    int next=e->selected+((input&PAD_UP)?-1:1);
    if(next>=0 && next<4) {
      e->selected=next;
      e->moved=now;
    }
  } else if(!e->pendingAction && (input&PAD_CROSS))e->pendingAction=PAD_CROSS;
  vmcUpdateSlots(e,now);
  if(!e->pendingAction || e->probe.active || e->count)return LUNA_CUBE_SUBMENU_STAY;
  int action=e->pendingAction;
  e->pendingAction=0;
  if(action==PAD_CIRCLE)return LUNA_CUBE_SUBMENU_BACK;
  if(action==PAD_CROSS) {
    int s=e->selected;
    if(s<2) {
      vmcProbeSlot(e,s);
      if(e->slots[s].formatted) {
        SaveCard card={.platform=e->slots[s].platform,.port=s};
        browseCardSaves(&card);
      }
    } else if(s==2)vmcPicker(e,NULL,NULL);
    else {
      SaveCard card={0};
      if(vmcNewCard(0,&card)) {
        strcpy(e->lastPath,card.path);
        e->selected=2;
        e->filter=card.platform;
        vmcPicker(e,NULL,NULL);
      }
    }
    if(s!=e->selected)e->focus=(LunaMenuFocus){0};
    vmcProbeSlot(e,0);
    vmcProbeSlot(e,1);
    e->lastProbe=e->moved=uiNowMs();
    // The parent resamples only on input frames. A deferred Open can finish
    // on an idle frame, so consume the nested screen's exit press here.
    if(!input)e->returnButtons=pollInput();
  }
  return LUNA_CUBE_SUBMENU_STAY;
}
