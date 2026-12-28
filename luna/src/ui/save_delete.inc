// Individual save deletion. The grid releases all readers and icon slots
// before opening this dialog. Copy and delete cannot run concurrently.
typedef enum {
  DELETE_CONFIRM, DELETE_BUSY, DELETE_SHRINK, DELETE_DONE, DELETE_FAILED
} SaveDeleteState;

typedef struct {
  const SaveCard *card;
  SaveEntry entry;
  SaveTargetCheck check;
  SaveCard archive;
  char root[32];
  char backup[LUNA_VMC_PATH];
  const char *error;
  int done,icon,confirm;
  unsigned progress,frame,spin;
  uint32_t opened,settled;
  SaveDeleteState state;
  LunaMenuFocus focus;
} SaveDelete;

static int saveDeleteAvailable(const SaveCard *card,const SaveEntry *entry) {
  if(card->port>=0)return savePhysicalCanDelete(card,entry);
  return card->port==-1 && saveDestinationAllowed(card->platform,card->path) &&
         saveVmcCanDelete(card,entry);
}

// Choose only the drive. A fresh card per deletion keeps earlier backups
// separate. Nothing is created until the user confirms the displayed path.
static int saveDeleteDestination(SaveDelete *d) {
  int platform=d->card->platform;
  BrowserRoot *roots=calloc(BROWSER_MAX_ROOTS,sizeof(*roots));
  if(!roots){ps1Message("Not enough memory to choose a backup drive.");return 0;}
  int count=vmcCollectRoots(platform,roots),selected=0;
  if(!count){free(roots);ps1Message(vmcNoStorageHelp());return 0;}
  if(count>1) {
    const char *labels[BROWSER_MAX_ROOTS];
    for(int i=0;i<count;i++)labels[i]=roots[i].label;
    selected=ps1Action("Back up save",d->entry.name,"Choose a drive for the required backup.",
                       labels,count,0);
  }
  if(selected<0){free(roots);return 0;}
  if(strlen(roots[selected].path)<sizeof(d->root))strcpy(d->root,roots[selected].path);
  free(roots);
  d->archive=(SaveCard){.platform=platform,.port=-1};
  char directory[256],name[48];
  int ps1=platform==LUNA_VMC_PS1;
  snprintf(name,sizeof(name),"Backup-%.10s-%08X.%s",d->entry.name+2,
           (unsigned)uiNowMs(),ps1?"vmc":"bin");
  if(!d->root[0] || !joinPath(directory,sizeof(directory),d->root,ps1?"POPS/CARDS":"VMC") ||
     !joinPath(d->archive.path,sizeof(d->archive.path),directory,name) ||
     !saveDestinationAllowed(platform,d->archive.path)) {
    ps1Message("Cannot use this drive for the backup.");
    return 0;
  }
  return 1;
}

static void saveDeleteLoad(SaveDelete *d) {
  int ps1=d->card->platform==LUNA_VMC_PS1;
  unsigned capacity=ps1?512:256*1024;
  unsigned char *data=malloc(capacity);
  if(!data)return;
  SaveIconSession session={0};
  int bytes=saveReadIcon(d->card,&d->entry,SAVE_ICON_DELETE,data,capacity,&session);
  if(bytes>0)d->icon=ps1?saveSpriteLoad(0,data,bytes):saveModelLoad(0,data,bytes);
  // A named delete model can itself be invalid. Try the normal artwork.
  if(!ps1 && !d->icon) {
    bytes=saveReadIcon(d->card,&d->entry,0,data,capacity,&session);
    if(bytes>0)d->icon=saveModelLoad(0,data,bytes);
  }
  saveIconClose(&session);
  free(data);
}

// One icon throughout. The extra PS2 turn is additive and frame-based.
// The downward motion and scale share the browser's 500 ms mode-6 curve.
static void saveDeletePreview(SaveDelete *d,int x,int y,int size,uint32_t now) {
  int ps1=d->card->platform==LUNA_VMC_PS1;
  float t=d->state==DELETE_SHRINK?saveMotionPhase(now,d->settled,500):0;
  if(t>=1 || d->state==DELETE_DONE)return;
  unsigned period=ps1?480:720;
  float phase=-.30f-(d->frame++%period)*(6.28318530718f/period);
  if(!ps1 && (d->state==DELETE_BUSY || d->state==DELETE_SHRINK))
    phase-=(d->spin++%30)*(6.28318530718f/30);
  float seconds=(now-d->opened)*.001f;
  float enter=saveMotionPhase(now,d->opened,200);
  float cy=y+(104.f/217)*size*t-14*(1-enter);
  float scale=size*(1-t);
  saveGlassStage(x,y,size,1-t);
  if(!d->icon)
    saveMenuText(x-60,x+60,cy-getFontLineHeight()/2,ps1?"PS1":"PS2",
                 saveGlassFade(HeaderTextColor,1-t));
  else if(ps1)saveSpritePreview(0,x,cy,scale,seconds,phase);
  else saveModelPreview(0,x,cy,scale,seconds,phase);
}

static void saveDeleteDraw(SaveDelete *d) {
  int w=gsGlobal->Width,bottom=gsGlobal->Height-footerHeight,line=getFontLineHeight();
  int mid=(bottom+58)/2,top=mid-134,base=mid+134;
  int left=36,right=w/2-20,split=w/2+10,cx=(split+w-24)/2;
  int ps1=d->card->platform==LUNA_VMC_PS1;
  int physical=d->card->port>=0;
  int finished=d->state==DELETE_DONE || d->state==DELETE_FAILED;
  uint32_t now=uiNowMs();
  saveGlassSheet(left-16,top,right+16,base);
  char text[256];
  if(physical)snprintf(text,sizeof(text),lunaText("Physical card in slot %d"),d->card->port+1);
  saveGridHeader(d->card,NULL,physical?text:d->card->path);
  // The slot is the source. Identify the separate recovery copy explicitly.
  if(physical) {
    char location[320];
    const char *label=d->state==DELETE_FAILED && d->backup[0]?"Backup verified":"Backup";
    snprintf(location,sizeof(location),"%s   /   %s",lunaText(label),d->archive.path);
    fileManagerFitText(location,w-64,text,sizeof(text),0);
  } else fileManagerFitText(d->card->path,w-64,text,sizeof(text),0);
  uiCubeMenuTextDraw(32,44*gsGlobal->Height/480+line+3,w-32,7,HeaderTextColor,text,0);
  int titleY=top+16;
  const char *heading=d->state==DELETE_CONFIRM?"Delete this save?":
      d->state==DELETE_DONE?"Save deleted":d->state==DELETE_FAILED?"Delete failed":"Deleting save";
  uiMenuInkDraw(left,titleY,right,7,lunaText(heading),0,LUNA_INK_HEADING,1);
  uiCubeMenuTextDraw(left,titleY+line+10,right,7,HeaderTextColor,d->entry.name,0);

  int caption=base-2*line-4;
  int size=caption-top-12;
  if(size>217)size=217;
  if(d->state==DELETE_DONE) {
    saveMenuText(split,w-24,mid-line,lunaText("Backup verified"),ColorSelectedText);
    saveMenuText(split,w-24,mid+5,lunaText(physical?"Copy back from Virtual Cards.":
                 "Restore replaces the entire card."),HeaderTextColor);
  } else saveDeletePreview(d,cx,(top+caption-10)/2,size,now);
  saveMenuText(split,w-24,caption,d->entry.title[0]?d->entry.title:d->entry.name,ColorSelectedText);
  unsigned blocks=(d->entry.bytes+8191)/8192;
  if(ps1)snprintf(text,sizeof(text),lunaText(blocks==1?"%u block":"%u blocks"),blocks);
  else snprintf(text,sizeof(text),"%u KB",(d->entry.bytes+1023)/1024);
  saveMenuText(split,w-24,caption+line+4,text,HeaderTextColor);

  int notice=titleY+2*line+24;
  if(d->state==DELETE_CONFIRM) {
    drawFileManagerWrapped(lunaText(physical?"LUNA will verify a backup of this save before deleting it.":
                           "LUNA will back up the entire card before deleting this save."),
                           left,notice,right,3,HeaderTextColor);
    const char *choices[]={lunaText("Cancel"),lunaText("Delete")};
    int first=base-2*line-38,step=line+14;
    int width=uiMenuInkWidth(choices[d->confirm],right-left);
    fileMenuClip(left-14,first-9,right+12,base-2);
    uiMenuRowFocusRepeat(&d->focus,d->confirm,0,left,first+d->confirm*step,width,line,1);
    fileMenuUnclip();
    for(int i=0;i<2;i++)
      uiMenuInkDraw(left,first+i*step,right,7,choices[i],0,LUNA_INK_LABEL,1);
    drawBrowserPageFooter(PROMPT_TWO(ICON_CIRCLE,lunaText("Back"),ICON_CROSS,lunaText("Select")));
  } else if(finished) {
    drawFileManagerWrapped(lunaText(d->error?d->error:physical?"This save is on a new virtual card.":
                           "Use Restore to load the backup from this card's folder."),
                           left,notice,right,4,HeaderTextColor);
    if(d->backup[0]) {
      const char *baseName=strrchr(d->backup,'/');
      fileManagerFitText(baseName?baseName+1:d->backup,right-left,text,sizeof(text),1);
      uiCubeMenuTextDraw(left,base-line-16,right,7,ColorSelectedText,text,0);
    }
    drawBrowserPageFooter(PROMPT_ONE(ICON_CIRCLE,lunaText("Back")));
  } else {
    unsigned progress=d->state==DELETE_SHRINK?99:
                      __atomic_load_n(&d->progress,__ATOMIC_RELAXED);
    if(progress>99)progress=99;
    const char *status=!physical?"Backing up and verifying the virtual card...":
       progress<20?"Creating the backup card...":progress<92?"Backing up and verifying the save...":
       "Deleting and checking the save...";
    drawFileManagerWrapped(lunaText(status),
                           left,notice,right,3,HeaderTextColor);
    snprintf(text,sizeof(text),"%u%%",progress);
    saveMenuText(left,right,base-line-43,text,ColorSelectedText);
    saveGridBox(left,base-28,right-left,4,glassLightColor(151,207,244,38));
    if(progress)saveGridBox(left,base-28,(right-left)*progress/100,4,glassLightColor(98,216,255,128));
    drawBrowserPageFooter(PROMPT_TEXT(lunaText(physical?"Keep the memory card and drive connected.":
                                                       "Keep the drive connected.")));
  }
  presentBrowserFrame();
}

// Use the same exclusive storage worker stack as Copy. A callback can never
// remove the icon. Wait for publication, verification and worker shutdown.
static SaveDelete *saveDeleteActive;
static void saveDeleteProgress(unsigned percent) {
  if(saveDeleteActive)__atomic_store_n(&saveDeleteActive->progress,percent,__ATOMIC_RELAXED);
}

static void saveDeleteFormatProgress(unsigned percent) {
  saveDeleteProgress(percent/5);
}

static void saveDeletePhysicalProgress(unsigned percent) {
  saveDeleteProgress(20+percent*4/5);
}

static void saveDeleteWorker(void *context) {
  SaveDelete *d=context;
  if(d->card->port==-1) {
    d->error=saveVmcDelete(d->card,&d->entry,d->backup,saveDeleteProgress);
  } else {
    char directory[256];
    int verified=0;
    d->error=savePhysicalUnchanged(d->card,&d->check);
    if(!d->error && !vmcStorageDirectory(d->card->platform,d->root,directory))
      d->error="Cannot open the backup folder. Nothing was deleted.";
    if(!d->error)d->error=lunaVmcCreate(d->archive.path,d->archive.platform,saveDeleteFormatProgress);
    if(!d->error)d->error=savePhysicalDelete(d->card,&d->entry,&d->check,&d->archive,
                                             saveDeletePhysicalProgress,&verified);
    if(verified)strcpy(d->backup,d->archive.path);
    else if(!d->error)d->error="Could not confirm the backup. Check the card.";
  }
  SignalSema(d->done);
  ExitThread();
}

static void saveDeleteRun(SaveDelete *d) {
  ee_sema_t semaphore={.init_count=0,.max_count=1};
  d->done=CreateSema(&semaphore);
  extern void *_gp;
  ee_thread_t thread={.func=saveDeleteWorker,.stack=saveTransferStack,
      .stack_size=sizeof(saveTransferStack),.gp_reg=&_gp,.initial_priority=0x28};
  int worker=d->done<0?-1:CreateThread(&thread);
  d->state=DELETE_BUSY;
  uint32_t start=uiNowMs();
  saveDeleteActive=d;
  if(worker>=0 && StartThread(worker,d)>=0) {
    do {
      saveDeleteDraw(d);
      pollInput();
    } while(lunaAnimationElapsed(LUNA_ANIM_DIALOG,uiNowMs()-start)<250 || PollSema(d->done)<0);
    deleteFinishedWorker(worker);
  } else {
    if(worker>=0)DeleteThread(worker);
    d->error="Could not start the operation. No save was deleted.";
  }
  saveDeleteActive=NULL;
  if(d->done>=0)DeleteSema(d->done);
  if(d->error) {
    d->state=DELETE_FAILED;
    return;
  }
  d->state=DELETE_SHRINK;
  d->settled=uiNowMs();
  do {
    saveDeleteDraw(d);
    pollInput();
  } while(lunaAnimationElapsed(LUNA_ANIM_DIALOG,uiNowMs()-d->settled)<750);
  d->state=DELETE_DONE;
}

// Rescan after every attempted write, even on errors.
static SaveDeleteState saveDeleteDialog(const SaveCard *card,const SaveEntry *entry,unsigned frame) {
  if(!saveDeleteAvailable(card,entry))return DELETE_CONFIRM;
  SaveDelete d={.card=card,.entry=*entry,.frame=frame};
  if(card->port>=0 && !saveDeleteDestination(&d))return DELETE_CONFIRM;
  const char *error=card->port>=0?savePhysicalDeleteReady(card,&d.entry,&d.check):
                                  saveVmcDeleteReady(card,&d.entry);
  if(error) {
    ps1Action("Delete save",entry->name,error,(const char *const[]){"Back"},1,0);
    return DELETE_FAILED;
  }
  saveDeleteLoad(&d);
  d.opened=uiNowMs();
  pollInput();
  for(;;) {
    saveDeleteDraw(&d);
    int input=readInput();
    if(input&(PAD_CIRCLE|PAD_TRIANGLE))break;
    if(lunaAnimationElapsed(LUNA_ANIM_DIALOG,uiNowMs()-d.opened)<250)continue;
    if(input&(PAD_LEFT|PAD_UP))d.confirm=0;
    else if(input&(PAD_RIGHT|PAD_DOWN))d.confirm=1;
    else if(input&PAD_CROSS) {
      if(!d.confirm)break;
      saveDeleteRun(&d);
      pollInput();
      do saveDeleteDraw(&d);
      while(!(readInput()&(PAD_CIRCLE|PAD_TRIANGLE|PAD_CROSS)));
      break;
    }
  }
  if(card->platform==LUNA_VMC_PS1)saveSpriteFree();
  else saveModelFree();
  return d.state;
}
