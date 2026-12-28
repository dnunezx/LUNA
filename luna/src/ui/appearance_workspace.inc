/* Appearance categories share the Settings crystals and reversible portals. */
typedef struct { AppearanceEditor *editor; int category; } AppearanceCubeCategory;

static int appearanceOpensProfile(const AppearanceEditor *s,int row) {
  return s->category==AP_MOTION && !s->animationEditor && (row==AP_CINEMATIC || row==AP_INSTANT);
}
static int appearanceIsReset(const AppearanceEditor *s,int row) {
  return (s->category==AP_THEMES && row==1) ||
         (s->category==AP_CUBES && row==AP_CUBE_RESET) ||
         (s->category==AP_START && row==AP_RING_RESET) ||
         (s->category==AP_MOTION && s->animationEditor && row==AP_ANIM_RESTORE);
}
static void appearanceCubeBegin(void *context) {
  AppearanceCubeCategory *category=context;
  AppearanceEditor *s=category->editor;
  s->category=category->category;
  if(s->rows[s->category]>=appearanceRowCount(s))s->rows[s->category]=0;
  s->pageFocus=(LunaCubePageFocus){.selected=-1};
}
static int appearanceDisabled(void *context,int row) {
  const AppearanceEditor *s=context;
  if(s->category!=AP_BACKGROUND || s->pending.background!=LIBRARY_BACKGROUND_ORBS)return 0;
  if(row==3 || row==4)return s->pending.orbsAppearance==ORBS_APPEARANCE_PS2_ORIGINAL;
  return row>=5 && s->pending.orbsTheme!=ORBS_THEME_LUNA;
}
static void appearanceCubeDraw(void *context,float opacity) {
  AppearanceEditor *s=((AppearanceCubeCategory *)context)->editor;
  int selected=s->rows[s->category];
  const char *action=appearanceOpensProfile(s,selected)?"Open":appearanceIsReset(s,selected)?"Reset":NULL;
  LunaCubePage page={.title=categories[s->category],.count=appearanceRowCount(s),
    .label=appearanceRowLabel,.value=appearanceRowValue,
    .description=appearanceRowDescription,.adjust=appearanceAdjust,
    .context=s,.sectionTitle="Appearance",.menuAccents=s->category==AP_INTERFACE,
    .disabled=appearanceDisabled,
    .firstRow=s->animationEditor?&s->animationFirst[s->animationEditor-1]:&s->firstRows[s->category]};
  if(s->category==AP_CUBES)page.listRight=302;
  if(s->category==AP_START)page.listBottom=266;
  if(s->animationEditor)
    page.title=s->animationEditor==AP_CINEMATIC?"Customize Cinematic":"Customize Instant";
  page.libraryFooter=action!=NULL;
  uiCubeSubmenuPageDraw(&page,selected,&s->pageFocus,opacity);
  if(s->category==AP_CUBES)uiCubeAppearancePreviewDraw(opacity,selected==AP_CUBE_MOTION);
  else if(s->category==AP_START) {
    static const LunaRingPreviewFocus focusByRow[AP_RING_COUNT]={
      [AP_RING]=LUNA_RING_PREVIEW_RING,
      [AP_EXTERIOR]=LUNA_RING_PREVIEW_EXTERIOR,
      [AP_INTERIOR]=LUNA_RING_PREVIEW_INTERIOR,
    };
    const LunaRingPreviewFocus focus=focusByRow[selected];
    if(focus!=LUNA_RING_PREVIEW_NONE)uiRingAppearancePreviewDraw(focus,opacity);
  }
  if(action) {
    ButtonPrompt prompts[]={{ICON_CROSS,lunaText(action)},{ICON_CIRCLE,lunaText("Back")}};
    uiCubeSubmenuFooterDraw(&(PromptBar){NULL,prompts,2},opacity);
  }
  uint64_t ink=GS_SETREG_RGBA(235,247,255,(int)(128*opacity));
  if(s->savedAt&&uiNowMs()-s->savedAt<1800U)
    drawTextWindow(gsGlobal->Width*525/640,gsGlobal->Height*24/480,
        gsGlobal->Width*608/640,gsGlobal->Height*50/480,7,ink,ALIGN_RIGHT,lunaText("Saved"));
}
static int appearanceCubeInput(void *context,int input) {
  AppearanceEditor *s=((AppearanceCubeCategory *)context)->editor;
  if(s->category==AP_MOTION && s->animationEditor && (input&(PAD_CIRCLE|PAD_TRIANGLE|PAD_START))) {
    s->animationRows[s->animationEditor-1]=s->rows[AP_MOTION];
    s->rows[AP_MOTION]=s->animationEditor;
    s->animationEditor=0;s->pageFocus.selected=-1;
    return LUNA_CUBE_SUBMENU_STAY;
  }
  if(input&(PAD_CIRCLE|PAD_TRIANGLE|PAD_START))return LUNA_CUBE_SUBMENU_BACK;
  int count=appearanceRowCount(s),*row=&s->rows[s->category];
  if(*row>=count)*row=0;
  if(input&(PAD_UP|PAD_L1)) {
    if(*row>0)(*row)--;
  } else if(input&(PAD_DOWN|PAD_R1)) {
    if(*row+1<count)(*row)++;
  } else if(appearanceOpensProfile(s,*row)) {
    if(input&PAD_CROSS) {
      s->animationEditor=*row;
      *row=s->animationRows[s->animationEditor-1];s->pageFocus.selected=-1;
    }
  } else if(appearanceIsReset(s,*row)) {
    if(input&PAD_CROSS)appearanceAdjust(s,*row,0);
  } else if(input&(PAD_LEFT|PAD_RIGHT|PAD_CROSS))
    appearanceAdjust(s,*row,input&PAD_LEFT?-1:1);
  return LUNA_CUBE_SUBMENU_STAY;
}
static void appearanceCubeLoop(AppearanceEditor *s) {
  AppearanceCubeCategory categoriesContext[AP_CATEGORY_COUNT];
  LunaCubeSubmenu submenus[AP_CATEGORY_COUNT];
  for(int i=0;i<AP_CATEGORY_COUNT;i++) {
    categoriesContext[i]=(AppearanceCubeCategory){s,i};
    submenus[i]=(LunaCubeSubmenu){.context=&categoriesContext[i],.begin=appearanceCubeBegin,
      .draw=appearanceCubeDraw,.input=appearanceCubeInput};
  }
  LunaCubeHub hub={.title="Appearance",.labels=categories,.count=AP_CATEGORY_COUNT,
    .submenus=submenus,.submenuCount=AP_CATEGORY_COUNT,.confirmRow=-1,
    .context=s,.description=appearanceHubDescription,.logo=CUBE_LOGO_SETTINGS_THEMED};
  int selected=0;
  uiCubeHubLoop(&selected,NULL,&hub);
}
