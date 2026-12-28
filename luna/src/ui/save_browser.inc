// Included by vmc_manager.inc. Keep individual transfers separate from
// whole-card import, assignment and recovery.
static int vmcPickDestination(const SaveCard *from,SaveCard *to);

static int saveDestinationAllowed(int platform,const char *path) {
  const char *relative=strchr(path,':');
  if(!relative)return 0;
  ++relative;
  if(strchr(relative,':') || strchr(relative,'\\') ||
      strstr(relative,".luna-") || strstr(relative,".backup-") ||
      strstr(relative,"/../") || strstr(relative,"/./"))return 0;
  if(platform==LUNA_VMC_PS1) {
#ifdef LUNA_ENABLE_PSXCORE
    return np_file_card_path_valid(relative);
#else
    return 0;
#endif
  }
  const char *ext=strrchr(relative,'.');
  return ext && (!strcasecmp(ext,".bin") || !strcasecmp(ext,".vmc") ||
                 !strcasecmp(ext,".ps2") || !strcasecmp(ext,".mc2"));
}

#include "save_sprite.inc"
#include "save_model.inc"

// Five rows cover the visible three plus overlapping scrolls.
// Indices here always refer to the original card.
enum { SAVE_GRID_SLOTS=15 };
_Static_assert((int)SAVE_SPRITE_SLOTS==SAVE_GRID_SLOTS && (int)SAVE_MODEL_SLOTS==SAVE_GRID_SLOTS,
               "Grid and icon cache sizes must match");

#include "save_grid_motion.inc"

typedef struct {
  int first,selected,loaded[SAVE_GRID_SLOTS],valid[SAVE_GRID_SLOTS],mode;
  SaveGridMotion motion;
  LunaMenuFocus focus;
  uint32_t opened;
  unsigned previewFrame;
  unsigned char *buffer;
  SaveIconSession session;
} SaveGrid;

static void saveGridRelease(SaveGrid *g) {
  saveIconClose(&g->session);
  saveSpriteFree();
  saveModelFree();
  free(g->buffer);
  g->buffer=NULL;
}

static void saveGridResume(SaveGrid *g,int count) {
  uint32_t now=uiNowMs();
  g->focus=(LunaMenuFocus){0};
  saveMotionReset(&g->motion,g->first,g->selected,now);
  // Consume buttons still held from the card picker or copy dialog.
  saveMotionInput(&g->motion,&g->first,&g->selected,count,pollInput(),now);
}

static void saveGridBegin(SaveGrid *g,int ps1,int count) {
  for(int i=0;i<SAVE_GRID_SLOTS;i++)g->loaded[i]=-1;
  g->buffer=malloc(ps1?512:256*1024);
  g->opened=uiNowMs();
  g->previewFrame=0;
  g->mode=0;
  saveGridResume(g,count);
}

// Favor the preview, then its three-row window. During motion the spare
// slots belong to rows in flight. At rest prefetch beyond both edges.
static void saveGridFetch(SaveGrid *g,const SaveCard *card,const SaveList *list) {
  int ps1=card->platform==LUNA_VMC_PS1;
  float row=saveMotionRow(&g->motion,uiNowMs());
  int target=g->first/3;
  int base=g->first-3;
  if(row<target-1)base-=3;
  if(row>target+1)base+=3;
  int end=((int)list->count+2)/3*3;
  if(base+SAVE_GRID_SLOTS>end)base=end-SAVE_GRID_SLOTS;
  if(base<0)base=0;
  for(int k=-1;k<SAVE_GRID_SLOTS;k++) {
    int index;
    if(k<0)index=g->selected;
    else if(k<9)index=g->first+k;
    else {
      index=base+k-9;
      if(index>=g->first)index+=9;
    }
    if(index>=(int)list->count)continue;
    int slot=index%SAVE_GRID_SLOTS;
    if(g->loaded[slot]==index)continue;
    int cap=ps1?512:256*1024;
    int bytes=g->buffer?saveReadIcon(card,&list->entries[index],0,
                                  g->buffer,cap,&g->session):0;
    g->loaded[slot]=index;
    g->valid[slot]=0;
    if(bytes>0)g->valid[slot]=ps1?saveSpriteLoad(slot,g->buffer,bytes):
                                  saveModelLoad(slot,g->buffer,bytes);
    else if(ps1)saveSpriteRelease(&saveSpriteTextures[slot]);
    else saveModelRelease(slot);
    break;
  }
}

// Center short labels. Let the settings renderer fit longer names at the
// configured font size and handle UTF-8 truncation just like other submenus.
static void saveMenuText(int left,int right,int y,const char *text,uint64_t color) {
  int inset=(right-left-(int)ceilf(getLineDrawWidth(text)))/2;
  uiCubeMenuTextDraw(left+(inset>0?inset:0),y,right,7,color,text,0);
}

static void saveMenuChoice(int left,int right,int y,const char *text) {
  int width=uiMenuInkWidth(text,right-left);
  uiMenuInkDraw(left+(right-left-width)/2,y,right,7,text,0,LUNA_INK_LABEL,1);
}

static void saveGridBox(int x,int y,int w,int h,uint64_t color) {
  gsKit_prim_sprite(gsGlobal,x,y,x+w,y+h,1,color);
}

// The grid and preview share LUNA's live background and glass tray.
static void saveGridLight(int x,int y,int rx,int ry,uint64_t color) {
  uint64_t edge=color&0xffffff;
  for(int i=0;i<24;i++) {
    unsigned a=i*65536u/24,b=(i+1)*65536u/24;
    gsKit_prim_triangle_gouraud(gsGlobal,x,y,
        x+discWave(a+16384)*rx/127,y+discWave(a)*ry/127,
        x+discWave(b+16384)*rx/127,y+discWave(b)*ry/127,2,color,edge,edge);
  }
}

// Memory Cards can also be drawn inside the settings crystal as it unfolds.
static uint64_t saveGlassFade(uint64_t color,float opacity) {
  if(opacity>=1)return color;
  unsigned alpha=(color>>24)&255;
  return (color&0xffffff)|((uint64_t)(alpha*fmaxf(0,opacity))<<24);
}

static void saveGlassBackground(void) {
  if(!browserBackdrop) {
    gsKit_TexManager_nextFrame(gsGlobal);
    gsKit_clear(gsGlobal,BGColor);
  }
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
  drawBrowserSheetBackground();
}

static void saveGlassBlend(void) {
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal,GS_SETREG_ALPHA(0,1,0,1,0),0);
}

static void saveGlassSheet(int left,int top,int right,int bottom) {
  saveGlassBackground();
  uiCubePanelGlassDraw(left,top,right,bottom,2,0x54);
  saveGlassBlend();
}

// Keep the settings wordmark on its own line, clear of the page title.
static void saveMenuLogo(float opacity) {
  drawSettingsLunaLogo(17,20*gsGlobal->Height/480.0f,6,
      saveGlassFade(GS_SETREG_RGBA(185,210,235,128),opacity),0);
}

static void saveGlassStage(int cx,int cy,int size,float opacity) {
  saveGridLight(cx,cy,size*2/3,size*3/5,saveGlassFade(glassCoverAccentColor(38),opacity));
  saveGridLight(cx,cy+size/2+2,size/2,12,saveGlassFade(glassLightColor(86,186,246,68),opacity));
  saveGridLight(cx,cy+size/2+1,size/3,6,saveGlassFade(GS_SETREG_RGBA(0,0,0,95),opacity));
}

static void saveGridHeader(const SaveCard *card,const SaveList *list,const char *label) {
  int ps1=card->platform==LUNA_VMC_PS1;
  const char *base=strrchr(label,'/');
  char title[288],space[88]="";
  snprintf(title,sizeof(title),"%s   /   %s",ps1?"PS1":"PS2",base?base+1:label);
  if(list) {
    if(ps1)snprintf(space,sizeof(space),lunaText("%u of 15 blocks free"),list->freeKB/8);
    else snprintf(space,sizeof(space),lunaText("%u KB free"),list->freeKB);
  }
  saveMenuLogo(1);
  int y=44*gsGlobal->Height/480,right=gsGlobal->Width-32;
  int spaceWidth=(int)ceilf(getLineDrawWidth(space));
  if(spaceWidth>gsGlobal->Width/2)spaceWidth=gsGlobal->Width/2;
  uiMenuInkDraw(32,y,right-spaceWidth-16,7,title,0,LUNA_INK_HEADING,1);
  if(space[0])uiCubeMenuTextDraw(right-spaceWidth,y,right,7,HeaderTextColor,space,1);
}

static void saveGridIcon(const SaveGrid *g,int ps1,int index,float x,float y,float size,
                         float seconds,float opacity,float light) {
  int slot=index%SAVE_GRID_SLOTS;
  if(g->loaded[slot]!=index || !g->valid[slot]) {
    char number[16];
    snprintf(number,sizeof(number),"%02d",index+1);
    saveMenuText(x-size/2,x+size/2,y-getFontLineHeight()/2,
        g->loaded[slot]!=index?"...":number,saveGlassFade(HeaderTextColor,opacity));
  } else if(ps1)saveSpriteTile(slot,x,y,size,seconds,opacity,light);
  else saveModelTile(slot,x,y,size,seconds,opacity,light);
}

#include "save_grid_geometry.inc"

typedef struct {
  SaveTile tile;
  int index;
  float lift,opacity;
} SaveGridCell;

// browser_grid targets the moving tile plane, 1.3 pitches plus 60 units
// of glow at a 92-unit pitch. Measure both axes after projection so the
// focus follows the perspective of the glass, independently of icon size.
static void saveGridFocus(SaveGrid *g,const SaveTile *tile,float opacity) {
  const SaveTilePoint *p=tile->corner;
  float sx=640.f/gsGlobal->Width,sy=480.f/gsGlobal->Height;
  float extent=(1.3f+60.f/92.f)/(.89f*2);
  float width=(p[1].x-p[0].x+p[2].x-p[3].x)*extent;
  float height=(p[3].y-p[0].y+p[2].y-p[1].y)*extent;
  uiMenuFocusPlaneDraw(&g->focus,g->selected,150,tile->x*sx,tile->y*sy,
                      width*sx,height*sy,opacity,3);
}

// At a row boundary the two outside rows share one row of screen space.
// Bring each column in slightly later, ending with the selected column.
static void saveGridTray(SaveGrid *g,int ps1,int count,int left,int top,int step,
                         uint32_t now,float seconds) {
  static const unsigned char delay[3][3]={{2,1,0},{0,2,1},{0,1,2}};
  float scroll=count?saveMotionRow(&g->motion,now):0;
  int base=(int)scroll;
  SaveGridCell cells[12]; // At most four rows intersect the pane.
  const SaveGridCell *target=NULL;
  int used=0;
  for(int r=base;r<=base+3;r++) {
    float local=r-scroll;
    float visible=fminf(1,fminf(1+local,3-local));
    if(visible<=0)continue;
    int entering=(local<0 && scroll>g->first/3) || (local>2 && scroll<g->first/3);
    for(int col=2;col>=0;col--) {
      SaveGridCell *c=&cells[used++];
      c->index=r*3+col;
      c->lift=c->index<count?saveMotionLift(&g->motion,c->index,now):0;
      float lag=entering ? .075f*delay[g->selected%3][col] : 0;
      c->opacity=fmaxf(0,(visible-lag)/(1-lag));
      float slide=(local<0?-1:1)*(1-c->opacity)*.35f;
      c->tile=saveTileProject(left,top,step,col,local+slide,c->lift);
      if(c->index==g->selected)target=c;
    }
  }

  // Let the soft halo fall off naturally beyond the tray. Only the
  // sliding tiles and their icons should have a hard clip boundary.
  if(count) {
    // A held direction can select the next row before it enters the
    // scissor. Start the glide now and keep updating the moving endpoint.
    SaveTile next;
    if(!target) {
      float row=g->selected/3-scroll;
      next=saveTileProject(left,top,step,g->selected%3,row+(row<0?-.35f:.35f),
                           saveMotionLift(&g->motion,g->selected,now));
    }
    saveGridFocus(g,target?&target->tile:&next,target?target->opacity:0);
  }

  // Clip the traveling rows only. The full-size preview and captions use
  // the normal screen bounds and the very same frame of the icon animation.
  gsKit_set_scissor(gsGlobal,GS_SETREG_SCISSOR(left-3,left+3*step+2,top-3,top+3*step+2));
  for(int pass=0;pass<2;pass++)for(int i=0;i<used;i++) {
    const SaveGridCell *c=&cells[i];
    if((c->index==g->selected)!=pass || c->opacity<=0)continue;
    const SaveTile *tile=&c->tile;
    float plate=c->index<count?saveMotionPlate(&g->motion,c->index,now):0;
    saveTileDraw(tile,plate,c->opacity*(c->index<count?1:.32f));
    if(c->index<count)
      saveGridLight(tile->x,tile->y+tile->size*.47f,tile->size*.55f,4,
                    saveGlassFade(GS_SETREG_RGBA(0,0,0,85),c->opacity));
  }
  for(int i=0;i<used;i++) {
    const SaveGridCell *c=&cells[i];
    if(c->index>=count || c->opacity<=0)continue;
    saveGridIcon(g,ps1,c->index,c->tile.x,c->tile.y,c->tile.size,seconds,c->opacity,
                 saveMotionIconLight(&g->motion,c->index,now));
  }
  gsKit_set_scissor(gsGlobal,GS_SETREG_SCISSOR(0,gsGlobal->Width-1,0,gsGlobal->Height-1));
}

static void saveGridPreview(SaveGrid *g,int ps1,int x,int y,int size,float seconds) {
  int slot=g->selected%SAVE_GRID_SLOTS;
  if(g->loaded[slot]!=g->selected || !g->valid[slot]) {
    saveGridIcon(g,ps1,g->selected,x,y,size,seconds,1,1);
    return;
  }
  // The browser turns the preview once per 720 updates (480 for the PS1
  // tilt cycle). The artwork itself stays on the same clock as its tile.
  unsigned period=ps1?480:720;
  float phase=-.30f-g->previewFrame*(6.28318530718f/period);
  if(ps1)saveSpritePreview(slot,x,y,size,seconds,phase);
  else saveModelPreview(slot,x,y,size,seconds,phase);
  if(++g->previewFrame==period)g->previewFrame=0;
}

#include "save_transfer.inc"
#include "save_delete.inc"

static void saveGridDraw(SaveGrid *g,const SaveCard *card,const SaveList *list,const char *label) {
  int ps1=card->platform==LUNA_VMC_PS1;
  int count=list?(int)list->count:0;
  const SaveEntry *entry=count?&list->entries[g->selected]:NULL;
  uint32_t now=uiNowMs();
  float seconds=(now-g->opened)*.001f;
  int w=gsGlobal->Width,bottom=gsGlobal->Height-footerHeight,line=getFontLineHeight();
  int step=(bottom-84-line)/3;
  if(step>92)step=92;
  if(step>(w-80)/6)step=(w-80)/6;
  int left=w/4+10-step*3/2,top=62+(bottom-62-3*step-line-6)/2;
  int split=w/2+12,right=w-24,cx=(split+right)/2;
  int info=top+3*step+7-line,caption=info+line+6;
  int size=info-top-24;
  if(size>217)size=217;
  int cy=(top+info-8)/2;
  char text[160];
  saveGlassBackground();
  saveGlassBlend();
  saveGridTray(g,ps1,count,left,top,step,now,seconds);
  saveGridHeader(card,list,label);

  // Keep a soft pool of light behind the original save artwork. Glass and
  // floor colors follow the theme while save textures keep their own palette.
  saveGlassStage(cx,cy,size,1);
  uint64_t clear=glassPresetColor(3,8,21,0),dark=glassPresetColor(3,8,21,82);
  gsKit_prim_quad_gouraud(gsGlobal,split,info-10,right,info-10,split,bottom,right,bottom,
                         2,clear,clear,dark,dark);

  if(entry) {
    saveGridPreview(g,ps1,cx,cy,size,seconds);
    const char *title=entry->interruptedDelete?lunaText("Interrupted deletion"):
                      entry->title[0]?entry->title:entry->name;
    saveMenuText(split,right,info,title,ColorSelectedText);
    if(g->mode || entry->interruptedDelete)snprintf(text,sizeof(text),"%s",entry->name);
    else if(ps1) {
      unsigned blocks=(entry->bytes+8191)/8192;
      snprintf(text,sizeof(text),lunaText(blocks==1?"%u block":"%u blocks"),blocks);
    } else {
      unsigned year=entry->created[6]+256u*entry->created[7];
      snprintf(text,sizeof(text),"%u KB",(entry->bytes+1023)/1024);
      if(year>=1980 && year<2200 && entry->created[4] && entry->created[5])
        snprintf(text+strlen(text),64,"   /   %04u-%02u-%02u",year,entry->created[5],entry->created[4]);
    }
    saveMenuText(split,right,caption,text,HeaderTextColor);
    snprintf(text,sizeof(text),"%d / %d",g->selected+1,count);
    saveMenuText(left,left+3*step,caption,text,HeaderTextColor);
    ButtonPrompt prompts[]={{ICON_CIRCLE,lunaText("Back")},
       {ICON_CROSS,lunaText(entry->copyable?"Copy":"Details")},
       {ICON_TRIANGLE,lunaText("Information")},{ICON_SQUARE,lunaText("Delete")}};
    int actions=g->mode || !entry->copyable?2:saveDeleteAvailable(card,entry)?4:3;
    drawBrowserPageFooter((PromptBar){NULL,prompts,actions});
  } else {
    vmcDrawCard(cx,cy,size,card->platform,card->port<0,.22f*sinf(seconds*1.65f),112);
    saveMenuText(split,right,info,lunaText(list?"No data.":"Reading saved games..."),ColorSelectedText);
    saveMenuText(left,left+3*step,caption,lunaText(list?"Saved games":"Keep the card connected."),HeaderTextColor);
    drawBrowserPageFooter(list?PROMPT_ONE(ICON_CIRCLE,lunaText("Back")):PROMPT_TEXT(lunaText("Please wait.")));
  }
  presentBrowserFrame();
}

static void browseCardSaves(const SaveCard *card) {
  SaveList *list=calloc(1,sizeof(*list));
  if(!list){ps1Message("Not enough memory to browse saves.");return;}
  char label[256];
  if(card->port<0)snprintf(label,sizeof(label),"%s",card->path);
  else snprintf(label,sizeof(label),lunaText("Physical card in slot %d"),card->port+1);
  SaveGrid grid={0};
reload:
  grid.opened=uiNowMs();
  saveGridDraw(&grid,card,NULL,label);
  const char *error=card->port<0?saveVmcList(card,list):savePhysicalList(card,list);
  if(error) {
    ps1Action("Saved games",label,error,(const char *const[]){"Back"},1,0);
    free(list);
    return;
  }
  if(!list->count) {
    do saveGridDraw(&grid,card,list,label);
    while(!(readInput()&(PAD_CIRCLE|PAD_TRIANGLE|PAD_CROSS)));
    free(list);
    return;
  }
  int ps1=card->platform==LUNA_VMC_PS1,count=(int)list->count;
  if(grid.selected>=count)grid.selected=count-1;
  if(grid.first>grid.selected)grid.first=grid.selected/3*3;
  saveGridBegin(&grid,ps1,count);
  for(;;) {
    const SaveEntry *entry=&list->entries[grid.selected];
    saveGridFetch(&grid,card,list);
    saveGridDraw(&grid,card,list,label);
    int held=pollInput();
    if(grid.mode)held&=~(PAD_LEFT|PAD_RIGHT|PAD_UP|PAD_DOWN);
    int input=saveMotionInput(&grid.motion,&grid.first,&grid.selected,count,held,uiNowMs());
    if(entry!=&list->entries[grid.selected])grid.previewFrame=0;
    if(input&(PAD_CIRCLE|PAD_TRIANGLE)) {
      if(grid.mode) {
        grid.mode=0;
        saveGridResume(&grid,count);
      } else if(input&PAD_CIRCLE)break;
      else grid.mode=1;
    } else if(input&PAD_CROSS) {
      if(!entry->copyable) {
        ps1Action("Save details",entry->name,entry->interruptedDelete?
                  "Keep this folder. Copy the backup from Virtual Cards to a healthy card with room.":
                  "This save is protected or uses an unsupported layout.",
                  (const char *const[]){"Back"},1,0);
        saveGridResume(&grid,count);
      } else {
        saveGridRelease(&grid);
        saveCopyDialog(card,entry);
        saveGridBegin(&grid,ps1,count);
      }
    } else if((input&PAD_SQUARE) && !grid.mode && saveDeleteAvailable(card,entry)) {
      saveGridRelease(&grid);
      SaveDeleteState result=saveDeleteDialog(card,entry,grid.previewFrame);
      if(result!=DELETE_CONFIRM) {
        if(result==DELETE_DONE)grid.selected=grid.first=0;
        goto reload;
      }
      saveGridBegin(&grid,ps1,count);
    }
  }
  saveGridRelease(&grid);
  free(list);
}
