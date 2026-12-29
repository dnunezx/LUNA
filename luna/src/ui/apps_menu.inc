/* Keep the Apps hub window when returning from shortcut options and pickers. */
typedef struct {
  LunaApps *apps;
  int selected,firstRow,action,loadError;
  char status[160];
} AppsMenu;

static const char *appSaveError(int error) {
  return error==-EEXIST?"This app is already in Apps.":error==-ENOSPC?"The Apps list is full.":
      "Could not save Apps. Check the launcher drive.";
}
static int discoverAppShortcuts(LunaApps *apps,LunaAppDiscovery *discovery) {
  int error=0;
  BrowserRoot *roots=calloc(BROWSER_MAX_ROOTS,sizeof(*roots));if(!roots)return -ENOMEM;
  int count=collectDeviceRoots(roots,discovery);
  int imported=0;
  // Match OPL's precedence: memory-card OPL folder, then device prefixes.
  for(int i=0;i<count && !imported;i++) {
    char path[PATH_MAX+1];
    if(!strncmp(roots[i].path,"mc",2) && joinPath(path,sizeof(path),roots[i].path,"OPL/conf_apps.cfg"))
      imported=lunaAppsImportOPL(apps,path,discovery);
  }
  for(int i=count-1;i>=0 && !imported;i--) {
    char path[PATH_MAX+1];
    if(strncmp(roots[i].path,"mc",2) && joinPath(path,sizeof(path),roots[i].path,"conf_apps.cfg"))
      imported=lunaAppsImportOPL(apps,path,discovery);
  }
  if(imported<0){free(roots);return imported;}
  for(int i=0;i<count && !discovery->cancelled;i++) {
    char path[PATH_MAX+1];
    int result=0;
    int card=!strncmp(roots[i].path,"mc",2);
    int scanElfs=card || !strncmp(roots[i].path,"mmce",4);
    if(joinPath(path,sizeof(path),roots[i].path,"APPS"))
      result=lunaAppsScan(apps,path,scanElfs?APP_SCAN_APPS:APP_SCAN_TITLES,discovery);
    if(result>=0 && card)
      result=lunaAppsScan(apps,roots[i].path,APP_SCAN_CARD_ROOT,discovery);
    if(result>=0 && scanElfs && joinPath(path,sizeof(path),roots[i].path,"BOOT"))
      result=lunaAppsScan(apps,path,APP_SCAN_ELFS,discovery);
    if(result<0){error=result;break;}
  }
  free(roots);
  if(discovery->cancelled)return -ECANCELED;
  return error;
}

static int loadAppShortcuts(LunaApps *apps,LunaAppDiscovery *discovery) {
  int error=lunaAppsLoad(apps,discovery);
  if(discovery->cancelled)return -ECANCELED;
  // Opening a saved list respects intentional removals until an explicit rescan.
  if(error==-ENOMEM || apps->hasConfig)return error;
  apps->saveError=error;
  error=discoverAppShortcuts(apps,discovery);
  if(error)memset(apps,0,sizeof(*apps));
  return error;
}

typedef struct {
  LunaApps *apps;
  LunaAppDiscovery discovery;
  int done,error,rescan;
} AppsLoadJob;

static unsigned char appsLoadStack[32*1024] __attribute__((aligned(16)));

static void appLoadWorker(void *context) {
  AppsLoadJob *job=context;
  job->error=job->rescan?discoverAppShortcuts(job->apps,&job->discovery):
                         loadAppShortcuts(job->apps,&job->discovery);
  SignalSema(job->done);
  ExitThread();
}

static int loadAppsWithProgress(LunaApps *apps,int rescan) {
  ee_sema_t semaphore={.init_count=0,.max_count=1};
  AppsLoadJob job={.apps=apps,.done=CreateSema(&semaphore),.rescan=rescan};
  if(job.done<0)return -ENOMEM;
  extern void *_gp;
  ee_thread_t thread={.func=appLoadWorker,.stack=appsLoadStack,.stack_size=sizeof(appsLoadStack),
                      .gp_reg=&_gp,.initial_priority=0x28};
  int worker=CreateThread(&thread);
  if(worker<0 || StartThread(worker,&job)<0) {
    if(worker>=0)DeleteThread(worker);
    DeleteSema(job.done);
    return -ENOMEM;
  }
  int previous=pollInput();
  while(PollSema(job.done)<0) {
    int held=pollInput();
    if((held&~previous)&(PAD_CIRCLE|PAD_TRIANGLE))job.discovery.cancelled=1;
    previous=held;
    PromptBar prompts=job.discovery.cancelled?(PromptBar){0}:PROMPT_ONE(ICON_CIRCLE,lunaText("Cancel"));
    drawFileManagerList(lunaText("Apps"),"",lunaText("Please wait until the operation finishes."),
                        0,0,NULL,NULL,NULL,prompts);
  }
  // fileXio may still own an in-flight RPC when cancellation is requested.
  deleteFinishedWorker(worker);
  DeleteSema(job.done);
  return job.discovery.cancelled?-ECANCELED:job.error;
}

static void rescanApps(AppsMenu *menu) {
  LunaApps *apps=menu->apps;
  int initial=apps->count;
  const char *status;
  if(apps->saveError)status="Could not read Apps. Check the launcher drive.";
  else if(initial==LUNA_APP_LIMIT)status="The Apps list is full.";
  else {
    // Discovery only appends. Commit after the cancellable worker has stopped.
    int error=loadAppsWithProgress(apps,1);
    if(error)status=error==-ECANCELED?"Scan cancelled.":"Could not scan Apps.";
    else if(apps->count==initial)status="No new apps found.";
    else {
      error=lunaAppsSave(apps);
      status=error?appSaveError(error):apps->count==LUNA_APP_LIMIT?
          "Added new apps. The Apps list is full.":"Added new apps.";
    }
    if(error)apps->count=initial;
  }
  snprintf(menu->status,sizeof(menu->status),"%s",lunaText(status));
}

static void editAndAddApp(LunaApps *apps,const char *path,char *status,size_t size) {
  char name[LUNA_APP_NAME+1];lunaAppSuggestName(path,name,sizeof(name));
  if(editFileName(lunaText("App name"),name,sizeof(name),LUNA_APP_NAME)) {
    int error=lunaAppsAdd(apps,path,name);
    snprintf(status,size,"%s",lunaText(error?appSaveError(error):"Added to Apps."));
  }
}

static void addAppShortcut(const char *path,char *status,size_t size) {
  LunaApps *apps=calloc(1,sizeof(*apps));
  if(!apps){snprintf(status,size,"%s",lunaText("Not enough memory."));return;}
  int error=loadAppsWithProgress(apps,0);
  if(!error)editAndAddApp(apps,path,status,size);
  else if(error!=-ECANCELED)
    snprintf(status,size,"%s",lunaText("Could not read Apps. Check the launcher drive."));
  free(apps);
}
static int appPickerRow(int index,char *name,size_t size,char *detail,size_t detailSize,void *context) {
  BrowserEntry *entry=browserPaneEntry(context,index);if(!entry)return 0;
  snprintf(name,size,"%s",entry->name);snprintf(detail,detailSize,"%s",entry->isDirectory?">":"");return 1;
}
static int appFileMatches(const char *name) {
  size_t length=strlen(name);
  return length>4 && !strcasecmp(name+length-4,".elf");
}
static void appPickerStep(FileMenuWindow *window,BrowserPane *pane) {
  int first=pane->count,visible=pane->visibleCount;
  if(!fileMenuStep(window,pane))return;
  // During a scan only newly appended entries need filtering. A final sort
  // or a corrected directory flag can change earlier rows too.
  if(!pane->scanning)first=visible=0;
  // Sorting restores a name in the unfiltered directory. Locate that
  // same entry in the ELF-only list before exposing it to the controls.
  BrowserEntry *highlight=browserPaneEntry(pane,pane->selected);
  pane->visibleCount=visible;
  for(int i=first;i<pane->count;i++) {
    BrowserEntry *entry=&pane->entries[i];
    if(!entry->isDirectory && !appFileMatches(entry->name))continue;
    if(entry==highlight)pane->selected=pane->visibleCount;
    pane->visible[pane->visibleCount++]=i;
  }
  pane->selected=fileMenuMove(pane->selected,pane->visibleCount,0);
}
static int pickElfFile(char *path,size_t size,const char *title,int (*rootAllowed)(const char *)) {
  BrowserRoot *roots=calloc(BROWSER_MAX_ROOTS,sizeof(*roots));
  BrowserPane *pane=calloc(1,sizeof(*pane));
  if(!roots || !pane){free(roots);free(pane);return 0;}
  pane->root=-1;int rootCount=collectRoots(roots),result=0;
  if(rootAllowed) {
    int kept=0;
    for(int i=0;i<rootCount;i++)
      if(rootAllowed(roots[i].path))roots[kept++]=roots[i];
    rootCount=kept;
  }
  FileMenuWindow window={0};
  fileMenuSwitch(&window,0);
  char status[160]="";
  for(;;) {
    if(pane->root>=0)appPickerStep(&window,pane);
    int total=pane->root<0?rootCount:pane->visibleCount;
    int *selected=pane->root<0?&pane->rootSelected:&pane->selected;
    drawBrowserFrameSelected(lunaText(title),
        pane->root<0?lunaText("Devices"):pane->path,status,
        PROMPT_TWO(ICON_CROSS,lunaText("Select"),ICON_CIRCLE,lunaText("Back")),
        total,*selected,pane->root<0?rootRow:appPickerRow,
        pane->root<0?(void *)roots:(void *)pane,&window.list);
    int input=fileMenuInput(&window.list);
    if(input&PAD_TRIANGLE)break;
    if(input&PAD_CIRCLE) {
      if(pane->root<0)break;
      if(!strcmp(pane->path,roots[pane->root].path))fileMenuRoots(&window,pane);
      else if(!fileMenuUp(&window,pane,roots[pane->root].path))snprintf(status,sizeof(status),"%s",lunaText("Could not open this folder."));
    } else if((input&(PAD_UP|PAD_DOWN|PAD_L2|PAD_R2)) && total) {
      int step=input&(PAD_L2|PAD_R2)?LUNA_MENU_PANEL_ROWS:1;
      *selected=fileMenuMove(*selected,total,input&(PAD_UP|PAD_L2)?-step:step);
      pane->restoreName[0]='\0';
      window.restore=0;
    } else if(input&PAD_CROSS) {
      if(pane->root<0 && total) {
        if(fileMenuOpen(&window,pane,roots))status[0]=0;
        else snprintf(status,sizeof(status),"%s",lunaText("Could not open this device."));
      } else {
        BrowserEntry *entry=browserPaneEntry(pane,pane->selected);
        if(entry && entry->isDirectory) {
          if(!fileMenuEnter(&window,pane,entry->name))snprintf(status,sizeof(status),"%s",lunaText("Could not open this folder."));
        } else if(entry && !pane->scanning) {
          result=joinPath(path,size,pane->path,entry->name);
          if(result)break;
          snprintf(status,sizeof(status),"%s",lunaText("The current path is too long."));
        }
      }
    }
  }
  browserPaneDestroy(pane);free(pane);free(roots);return result;
}
static int appPickFile(char *path,size_t size) {
  return pickElfFile(path,size,"Choose application",NULL);
}
static const char *appOptionLabel(void *context,int index) {
  (void)context;
  static const char *const labels[]={"Rename","Move up","Move down","Locate ELF","Remove from Apps"};
  return labels[index];
}
static int appOptionDisabled(void *context,int row) {
  AppsMenu *menu=context;
  return (row==1 && menu->selected==0) || (row==2 && menu->selected+1>=menu->apps->count);
}
static void appOptions(AppsMenu *menu) {
  int selected=0,action=-1,frames=0,previous=pollInput();
  LunaCubePageFocus focus={.selected=-1};
  LunaCubePage page={.title="App options",.sectionTitle="Apps",.count=5,
      .subtitle=menu->apps->items[menu->selected].name,.label=appOptionLabel,
      .context=menu,.disabled=appOptionDisabled,.libraryFooter=1};
  for(;;) {
    gsKit_TexManager_nextFrame(gsGlobal);
    gsKit_clear(gsGlobal,BGColor);
    gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
    drawBrowserSheetBackground();
    uiCubePanelGlassDraw(gsGlobal->Width*22/640,gsGlobal->Height*99/480,
        gsGlobal->Width*518/640,gsGlobal->Height*383/480,4,0);
    uiCubeSubmenuPageDraw(&page,selected,&focus,1);
    drawBrowserPageFooter(PROMPT_TWO(ICON_CROSS,lunaText("Select"),ICON_CIRCLE,lunaText("Back")));
    presentBrowserFrame();
    int held=pollInput(),input=held&~previous;previous=held;
    focus.repeated=uiMenuRepeatInput(held,input,&frames,gsGlobal->Mode==GS_MODE_PAL?50:60);
    input|=focus.repeated;
    if(input&(PAD_CIRCLE|PAD_TRIANGLE))break;
    if(input&PAD_UP){if(selected>0)selected--;}
    else if(input&PAD_DOWN){if(selected+1<page.count)selected++;}
    else if((input&PAD_CROSS) && !appOptionDisabled(menu,selected)){action=selected;break;}
  }
  uiCubePanelGlassClose();
  uiMenuFocusClose();
  uiMenuTextClose();
  if(action<0)return;
  LunaApps *backup=malloc(sizeof(*backup));if(!backup)return;
  memcpy(backup,menu->apps,sizeof(*backup));
  int index=menu->selected,changed=0;
  LunaApp *app=&menu->apps->items[index];char path[PATH_MAX+1];
  if(action==0)changed=editFileName(lunaText("App name"),app->name,sizeof(app->name),LUNA_APP_NAME);
  else if(action==1 || action==2) {
    int other=index+(action==1?-1:1);
    if(other>=0 && other<menu->apps->count) {
      menu->apps->items[index]=backup->items[other];menu->apps->items[other]=backup->items[index];
      menu->selected=other;changed=1;
    }
  } else if(action==3) {
    if(appPickFile(path,sizeof(path))) {
        char stored[PATH_MAX+1];
        if(lunaAppsStorePath(path,stored,sizeof(stored))){free(backup);return;}
        int duplicate=0;for(int i=0;i<menu->apps->count;i++)if(i!=index && !strcmp(menu->apps->items[i].elf,stored))duplicate=1;
        if(!duplicate){strcpy(app->elf,stored);changed=1;}
        else snprintf(menu->status,sizeof(menu->status),"%s",lunaText("This app is already in Apps."));
    }
  } else if(action==4) {
    drawFileManagerList(lunaText("Remove from Apps"),app->name,lunaText("Remove this shortcut? The ELF will be kept."),
        0,0,NULL,NULL,NULL,PROMPT_TWO(ICON_CROSS,lunaText("Remove"),ICON_CIRCLE,lunaText("Cancel")));
    if(waitForInput(PAD_CROSS|PAD_CIRCLE)&PAD_CROSS) {
      memmove(app,app+1,(menu->apps->count-index-1)*sizeof(*app));menu->apps->count--;changed=1;
      if(menu->selected>=menu->apps->count)menu->selected=menu->apps->count?menu->apps->count-1:0;
    }
  }
  if(changed) {
    int error=lunaAppsSave(menu->apps);
    if(error){memcpy(menu->apps,backup,sizeof(*backup));menu->selected=index;}
    snprintf(menu->status,sizeof(menu->status),"%s",lunaText(error?appSaveError(error):"Saved"));
  } else if(action==0)memcpy(menu->apps,backup,sizeof(*backup));
  free(backup);
}

enum { APP_ACTION_LAUNCH,APP_ACTION_ADD,APP_ACTION_OPTIONS,APP_ACTION_RESCAN };
static const char *appHubDescription(void *context,int row) {
  AppsMenu *menu=context;
  if(menu->status[0])return menu->status;
  if(!menu->apps->count)return "No apps yet. Press X to add an ELF.";
  return menu->apps->items[row].elf;
}
static void appHubFooter(void *context,float opacity) {
  AppsMenu *menu=context;
  const ButtonPrompt empty[]={{ICON_CROSS,lunaText("Add app")},{ICON_SELECT,lunaText("Rescan")},
      {ICON_CIRCLE,lunaText("Back")}};
  const ButtonPrompt buttons[]={{ICON_CROSS,lunaText("Launch")},{ICON_SQUARE,lunaText("Add app")},
      {ICON_TRIANGLE,lunaText("Options")},{ICON_SELECT,lunaText("Rescan")},{ICON_CIRCLE,lunaText("Back")}};
  uiCubeSubmenuFooterDraw(&(PromptBar){NULL,menu->apps->count?buttons:empty,menu->apps->count?5:3},opacity);
}
static int appHubInput(void *context,int input) {
  AppsMenu *menu=context;
  if(!menu->loadError && (input&PAD_SELECT)) {
    menu->action=APP_ACTION_RESCAN;return LUNA_CUBE_SUBMENU_DONE;
  }
  if(!menu->loadError && (input&PAD_SQUARE)) {
    menu->action=APP_ACTION_ADD;return LUNA_CUBE_SUBMENU_DONE;
  }
  if(!menu->loadError && menu->apps->count && (input&PAD_TRIANGLE)) {
    menu->action=APP_ACTION_OPTIONS;return LUNA_CUBE_SUBMENU_DONE;
  }
  if(!menu->loadError && (input&(PAD_UP|PAD_DOWN|PAD_LEFT|PAD_RIGHT|PAD_L1|PAD_R1|PAD_L2|PAD_R2)))
    menu->status[0]=0;
  return LUNA_CUBE_SUBMENU_STAY;
}
static void uiAppsLoop(void) {
  AppsMenu *menu=calloc(1,sizeof(*menu));if(!menu)return;
  menu->apps=calloc(1,sizeof(*menu->apps));if(!menu->apps){free(menu);return;}
  menu->loadError=loadAppsWithProgress(menu->apps,0);
  if(menu->loadError==-ECANCELED){uiCubePanelGlassClose();free(menu->apps);free(menu);return;}
  if(menu->loadError)snprintf(menu->status,sizeof(menu->status),"%s",lunaText("Could not read Apps. Check the launcher drive."));
  for(;;) {
    const char *labels[LUNA_APP_LIMIT];
    for(int i=0;i<menu->apps->count;i++)labels[i]=menu->apps->items[i].name;
    if(!menu->apps->count)labels[0]="Add app";
    LunaCubeHub hub={.title="Apps",.labels=labels,.count=menu->apps->count?menu->apps->count:1,
      .confirmRow=-1,.context=menu,.description=appHubDescription,.input=appHubInput,
      .footer=appHubFooter,.scrollable=1,.firstRow=&menu->firstRow,.literalLabels=menu->apps->count!=0};
    menu->action=APP_ACTION_LAUNCH;
    int row=uiCubeHubLoop(&menu->selected,NULL,&hub);
    if(row<0)break;
    if(menu->action==APP_ACTION_RESCAN)rescanApps(menu);
    else if(menu->action==APP_ACTION_ADD || !menu->apps->count) {
      char path[PATH_MAX+1];
      if(!menu->loadError && appPickFile(path,sizeof(path))) {
        int priorCount=menu->apps->count;
        editAndAddApp(menu->apps,path,menu->status,sizeof(menu->status));
        if(menu->apps->count>priorCount)menu->selected=menu->apps->count-1;
      }
    } else if(menu->action==APP_ACTION_OPTIONS)appOptions(menu);
    else {
      LunaApp *app=&menu->apps->items[row];
      drawFileManagerList(lunaText("Launch ELF"),app->name,
          lunaText("Launch this application and leave LUNA?"),0,0,NULL,NULL,NULL,
          PROMPT_TWO(ICON_CROSS,lunaText("Launch"),ICON_CIRCLE,lunaText("Cancel")));
      if(waitForInput(PAD_CROSS|PAD_CIRCLE)&PAD_CROSS) {
        char path[PATH_MAX+1];
        if(!lunaAppsResolve(app->elf,path,sizeof(path))) {
          FileOpenProgress progress={.path=path,.application=1};
          const char *error=lunaHomebrewPrepareWithArgument(path,app->argument,drawFileOpenProgress,&progress);
          if(error)snprintf(menu->status,sizeof(menu->status),"%s",lunaText(error));
          else {uiCubePanelGlassClose();free(menu->apps);free(menu);lunaHomebrewExecute();}
        } else snprintf(menu->status,sizeof(menu->status),"%s",lunaText("App unavailable. Use Locate ELF in Options."));
      }
    }
  }
  uiCubePanelGlassClose();free(menu->apps);free(menu);
}
