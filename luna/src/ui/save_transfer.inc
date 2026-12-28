// Included by save_browser.inc after the grid has released its icon slots.
// Both cards are visible throughout selection, copying and verification.
typedef enum {
  TRANSFER_CONFIRM, TRANSFER_POSE, TRANSFER_COPYING,
  TRANSFER_VERIFIED, TRANSFER_FAILED, TRANSFER_COMPLETE
} SaveTransferState;

typedef struct {
  const SaveCard *from, *to;
  const SaveEntry *entry;
  SaveVmcTarget target;
  uint32_t opened, poseStart, started, stageStart;
  unsigned frame, copyFrame;
  int normalSlot, copySlot, confirm, backedUp;
  SaveTransferState state;
  unsigned progress;
  LunaMenuFocus focus;
} SaveTransfer;

static void saveTransferLoad(SaveTransfer *t) {
  int ps1=t->from->platform==LUNA_VMC_PS1;
  unsigned capacity=ps1?512:256*1024;
  unsigned char *data=malloc(capacity);
  t->normalSlot=t->copySlot=-1;
  if(!data)return;
  SaveIconSession session={0};
  int bytes=saveReadIcon(t->from,t->entry,0,data,capacity,&session);
  if(bytes>0 && (ps1?saveSpriteLoad(0,data,bytes):saveModelLoad(0,data,bytes)))
    t->normalSlot=0;
  t->copySlot=t->normalSlot;
  if(!ps1) {
    bytes=saveReadIcon(t->from,t->entry,1,data,capacity,&session);
    if(bytes>0 && saveModelLoad(1,data,bytes)) {
      t->copySlot=1;
      if(t->normalSlot<0)t->normalSlot=1;
    }
  }
  saveIconClose(&session);
  free(data);
}

// Only the save moves. Stage both poses between the existing glass cards.
// Nexus uses a 217-unit icon, scaled to .7, at +120 and -50 in scene space.
// Center that pair on LUNA's shorter panel and invert Y for screen space.
static void saveTransferIcons(SaveTransfer *t,int mid,int y,int room,uint32_t now) {
  int ps1=t->from->platform==LUNA_VMC_PS1;
  int copying=t->state==TRANSFER_COPYING,failed=t->state==TRANSFER_FAILED;
  int success=t->state==TRANSFER_VERIFIED || t->state==TRANSFER_COMPLETE;
  float unit=room/334.f,size=217*.7f*unit;
  unsigned period=ps1?480:720;
  float phase=-.30f-(t->frame%period)*(6.28318530718f/period);
  float seconds=(now-t->opened)*.001f;
  float entry=saveMotionPhase(now,t->opened,200);
  float cy=y-85*unit*entry,original=size*(1+(1-entry)*(.30f/.70f));
  int pose=t->state==TRANSFER_POSE || copying;
  int slot=pose?t->copySlot:t->normalSlot;
  float sourceTime=pose && slot!=t->normalSlot?(now-t->poseStart)*.001f:seconds;
  saveGridLight(mid,cy,original*.64f,original*.55f,glassCoverAccentColor(38));
  if(slot<0)
    saveMenuText(mid-48,mid+48,cy-getFontLineHeight()/2,ps1?"PS1":"PS2",HeaderTextColor);
  else if(ps1)saveSpriteTransfer(slot,mid,cy,original,seconds,phase,1);
  else saveModelTransfer(slot,mid,cy,original,sourceTime,phase,1,1);
  t->frame++;
  if(!copying && !success && !failed)return;

  // The duplicate starts half-height on PS2 and half-size on PS1. Speed
  // up only its embedded PS2 animation. Both meshes share one turn angle.
  unsigned elapsed=lunaAnimationElapsed(LUNA_ANIM_DIALOG,now-t->stageStart);
  float amount=copying?0:saveMotionPhase(now,t->stageStart,500);
  float scale=.5f+(failed?-.5f:.5f)*amount;
  float opacity=copying?fminf(1,elapsed/150.f):
                failed && elapsed>350?fmaxf(0,(500.f-elapsed)/150.f):1;
  if(opacity<=0 || scale<=0)return;
  cy=y+(121.4f+(failed?36.4f:-36.4f)*amount)*unit;
  float width=ps1?size*scale:failed?size*(1-amount):size;
  saveGridLight(mid,cy,width*.64f,size*scale*.55f,
                saveGlassFade(glassCoverAccentColor(46),opacity));
  if(t->normalSlot<0)
    saveMenuText(mid-48,mid+48,cy-getFontLineHeight()/2,ps1?"PS1":"PS2",
                 saveGlassFade(HeaderTextColor,opacity));
  else if(ps1) {
    if(!success)phase-=((t->frame-1-t->copyFrame)%480)*(6.28318530718f/480);
    saveSpriteTransfer(0,mid,cy,width,seconds,phase,opacity);
  } else {
    float clip=success?seconds:(now-t->started)*.003f;
    saveModelTransfer(t->normalSlot,mid,cy,width,clip,phase,failed?.5f:scale,opacity);
  }
}

static void saveTransferCard(const SaveCard *card,int x,int y,int half,int height,int destination,
                             float seconds) {
  half-=10;
  saveGlassStage(x,y,height,1);
  saveMenuText(x-half,x+half,y-height/2-getFontLineHeight()-6,
      lunaText(destination?"Destination":"Source"),HeaderTextColor);
  float angle=0.18f+0.09f*sinf(seconds*1.6f);
  vmcDrawCard(x,y,height,card->platform,card->port<0,destination?-angle:angle,128);
  char label[256];
  if(card->port>=0)
    snprintf(label,sizeof(label),"%s",lunaText(card->port?"Memory Card 2":"Memory Card 1"));
  else {
    const char *base=strrchr(card->path,'/');
    fileManagerFitText(base?base+1:card->path,half*2-2,label,sizeof(label),1);
  }
  saveMenuText(x-half,x+half,y+height/2+8,label,ColorSelectedText);
}

static void saveTransferDraw(SaveTransfer *t) {
  int active=t->state!=TRANSFER_CONFIRM,complete=t->state==TRANSFER_COMPLETE;
  int physical=t->to->port>=0;
  int w=gsGlobal->Width,mid=w/2,bottom=gsGlobal->Height-footerHeight;
  int line=getFontLineHeight(),heading=44*gsGlobal->Height/480;
  int top=heading+2*line+10,base=bottom-3*line-33;
  int center=w/5,half=center-24,y=(top+base)/2;
  int height=base-top-2*line-36;
  if(height>166)height=166;
  if(height<74)height=74;
  uint32_t now=uiNowMs();
  float seconds=(now-t->opened)*0.001f;
  uint64_t accent=glassLightColor(98,216,255,128);

  // Render the two panes before their artwork so the glass stays behind it.
  saveGlassSheet(center-half,top,center+half,base);
  uiCubePanelGlassDraw(w-center-half,top,w-center+half,base,2,0x54);
  gsKit_set_test(gsGlobal,GS_ZTEST_OFF);
  saveMenuLogo(1);
  uiMenuInkDraw(32,heading,w-32,7,lunaText(complete?"Save copied":
                physical?"Copy to physical card":"Copy to virtual card"),
                0,LUNA_INK_HEADING,1);
  char title[288];
  snprintf(title,sizeof(title),"%s   /   %s",t->from->platform==LUNA_VMC_PS1?"PS1":"PS2",
           t->entry->title[0]?t->entry->title:t->entry->name);
  saveMenuText(34,w-34,top-line-4,title,ColorSelectedText);
  saveTransferCard(t->from,center,y,half,height,0,seconds);
  saveTransferCard(t->to,w-center,y,half,height,1,seconds);

  saveTransferIcons(t,mid,y,base-top,now);

  char path[256];
  if(!physical)fileManagerFitText(t->to->path,w-74,path,sizeof(path),1);
  else if(active)
    snprintf(path,sizeof(path),lunaText("Physical card in slot %d"),t->to->port+1);
  else snprintf(path,sizeof(path),"%s",lunaText("Existing saves will not be overwritten."));
  saveMenuText(36,w-36,bottom-3*line-25,path,HeaderTextColor);
  if(active) {
    // VMC writes have two 0..100 passes. Show the same overall percentage
    // in the caption and the bar, reserving 100 for the acknowledged result.
    unsigned pass=t->progress/101,percent=t->progress%101;
    unsigned progress=complete?100:t->state==TRANSFER_VERIFIED?99:
                      physical?percent:pass*50+percent*45/100;
    char status[128];
    if(complete)snprintf(status,sizeof(status),"%s",lunaText("Copy verified. The original save is unchanged."));
    else if(t->state==TRANSFER_FAILED)
      snprintf(status,sizeof(status),"%s",lunaText("Could not copy the save."));
    else if(physical || t->state==TRANSFER_VERIFIED)
      snprintf(status,sizeof(status),lunaText("Copying and verifying save... %u%%"),progress);
    else if(percent==100)
      snprintf(status,sizeof(status),"%s",lunaText(pass?"Installing verified save...":"Copying and checking the save..."));
    else snprintf(status,sizeof(status),lunaText(pass?"Backing up destination... %u%%":"Preparing working copy... %u%%"),progress);
    saveMenuText(36,w-36,bottom-2*line-17,status,ColorSelectedText);
    saveGridBox(54,bottom-line-3,w-108,4,glassLightColor(151,207,244,38));
    if(progress)saveGridBox(54,bottom-line-3,(w-108)*progress/100,4,accent);
    drawBrowserPageFooter(complete?PROMPT_ONE(ICON_CIRCLE,lunaText("Back")):
        PROMPT_TEXT(lunaText("Keep both cards and drives connected.")));
  } else {
    const char *notice=!physical?"LUNA will back up the destination card.":
        t->backedUp?"Copyable saves backed up and verified.":"Back up the physical card before copying.";
    saveMenuText(36,w-36,bottom-2*line-20,lunaText(notice),HeaderTextColor);
    const char *choices[]={lunaText("Cancel"),lunaText("Copy save")};
    int halfButton=w/9-6,button=mid+(t->confirm?1:-1)*w/8;
    int width=uiMenuInkWidth(choices[t->confirm],2*halfButton);
    fileMenuClip(0,bottom-line-17,w,bottom);
    uiMenuRowFocusRepeat(&t->focus,t->confirm,0,button-(width+1)/2,
                         bottom-line-9,width,line,1);
    fileMenuUnclip();
    for(int i=0;i<2;i++) {
      button=mid+(i?1:-1)*w/8;
      saveMenuChoice(button-halfButton,button+halfButton,bottom-line-9,choices[i]);
    }
    drawBrowserPageFooter(PROMPT_TWO(ICON_CIRCLE,lunaText("Back"),ICON_CROSS,lunaText("Select")));
  }
  presentBrowserFrame();
}

// Only the worker touches storage. The callback has no context parameter,
// so the modal dialog owns one job until the worker has exited. Publish the
// pass and percentage together, even if both passes finish in one frame.
typedef struct {
  SaveTransfer *transfer;
  const SaveTargetCheck *check;
  const char *error;
  int done;
  unsigned progress;
} SaveTransferJob;

static SaveTransferJob *saveTransferActive;
static unsigned char saveTransferStack[32*1024] __attribute__((aligned(64)));

static void saveTransferProgress(unsigned percent) {
  SaveTransferJob *job=saveTransferActive;
  if(!job)return;
  unsigned previous=__atomic_load_n(&job->progress,__ATOMIC_RELAXED);
  if(job->transfer->to->port>=0) {
    if(percent>=100)return;
  } else if(previous>=100)percent+=101;
  __atomic_store_n(&job->progress,percent,__ATOMIC_RELAXED);
}

static void saveTransferWorker(void *context) {
  SaveTransferJob *job=context;
  const SaveTransfer *t=job->transfer;
  job->error=t->to->port>=0?
      savePhysicalCopy(t->from,t->entry,t->to,saveTransferProgress,job->check):
      saveVmcCopy(t->from,t->entry,t->to,saveTransferProgress,&t->target);
  SignalSema(job->done);
  ExitThread();
}

static void saveTransferAnimate(SaveTransfer *t,SaveTransferState state,unsigned duration) {
  t->state=state;
  t->stageStart=uiNowMs();
  do {
    saveTransferDraw(t);
    pollInput();
  } while(lunaAnimationElapsed(LUNA_ANIM_DIALOG,uiNowMs()-t->stageStart)<duration);
}

static const char *saveTransferRun(SaveTransfer *t,const SaveTargetCheck *check) {
  ee_sema_t semaphore={.init_count=0,.max_count=1};
  SaveTransferJob job={.transfer=t,.check=check,.done=CreateSema(&semaphore)};
  extern void *_gp;
  ee_thread_t thread={.func=saveTransferWorker,.stack=saveTransferStack,
      .stack_size=sizeof(saveTransferStack),.gp_reg=&_gp,.initial_priority=0x28};
  int worker=job.done<0?-1:CreateThread(&thread);
  if(worker>=0) {
    t->poseStart=uiNowMs();
    saveTransferAnimate(t,TRANSFER_POSE,250);
    t->state=TRANSFER_COPYING;
    t->started=t->stageStart=uiNowMs();
    t->copyFrame=t->frame;
    saveTransferActive=&job;
    if(StartThread(worker,&job)>=0) {
      // Keep the reveal visible for fast saves. A callback at 100% may
      // still be followed by a verification, close or publication error.
      do {
        t->progress=__atomic_load_n(&job.progress,__ATOMIC_RELAXED);
        saveTransferDraw(t);
        pollInput();
      } while(lunaAnimationElapsed(LUNA_ANIM_DIALOG,uiNowMs()-t->started)<250 ||
              PollSema(job.done)<0);
      deleteFinishedWorker(worker);
      t->progress=job.progress;
    } else {
      DeleteThread(worker);
      worker=-1;
    }
    saveTransferActive=NULL;
  }
  if(job.done>=0)DeleteSema(job.done);
  if(worker<0)return "Could not start the copy. No save was written.";
  saveTransferAnimate(t,job.error?TRANSFER_FAILED:TRANSFER_VERIFIED,750);
  return job.error;
}

static int vmcNewCard(int platform,SaveCard *out);

static void saveBackupProgress(unsigned percent) {
  static unsigned last;
  if(percent && percent==last)return;
  last=percent;
  char status[96];
  snprintf(status,sizeof(status),lunaText("Backing up copyable saves... %u%%"),percent);
  ps1StatusFrame(status,PROMPT_TEXT(lunaText("Keep both cards and drives connected.")));
}

static int savePhysicalConfirmBackup(const SaveCard *to,const SaveEntry *entry,
                                     SaveTargetCheck *check,SaveTransfer *transfer) {
  const char *error=savePhysicalReady(to,entry,check);
  if(!error && check->nonempty) {
    const char *choices[]={"Cancel","Back up saves","Continue without backup"};
    int action=ps1Action("Back up saves",lunaText(to->port?"Memory Card 2":"Memory Card 1"),
        "Only copyable saves go to a new virtual card.",choices,3,0);
    if(action<=0)return 0;
    if(action==1) {
      SaveCard backup={0};
      if(!vmcNewCard(to->platform,&backup))return 0;
      error=savePhysicalUnchanged(to,check);
      if(!error) {
        saveBackupProgress(0);
        error=savePhysicalBackup(to,&backup,saveBackupProgress,check);
      }
      if(!error)error=savePhysicalUnchanged(to,check);
      if(!error)transfer->backedUp=1;
    }
  }
  if(error)ps1Action("Copy to physical card","",error,(const char *const[]){"Back"},1,0);
  return !error;
}

static void saveCopyDialog(const SaveCard *from,const SaveEntry *entry) {
  SaveCard to={.platform=from->platform,.port=-1};
  if(!entry->copyable || !vmcPickDestination(from,&to))return;
  int physical=to.port>=0;
  if(to.platform!=from->platform || (physical ? (to.port>1 || from->port!=-1) :
      (to.port!=-1 || !saveDestinationAllowed(to.platform,to.path)))) {
    ps1Message("Choose a supported working memory card.");
    return;
  }
  if(!physical && from->port<0 && !strcasecmp(from->path,to.path)) {
    ps1Message("Choose a different destination card.");
    return;
  }
  SaveTransfer transfer={.from=from,.to=&to,.entry=entry};
  SaveTargetCheck check={0};
  if(physical && !savePhysicalConfirmBackup(&to,entry,&check,&transfer))return;
  if(!physical) {
    const char *error=saveVmcReady(&to,&transfer.target,vmcProgress);
    if(error){ps1Message(error);return;}
  }
  int ps1=from->platform==LUNA_VMC_PS1;
  saveTransferLoad(&transfer);
  transfer.opened=uiNowMs();
  const char *error=NULL;
  for(;;) {
    saveTransferDraw(&transfer);
    int input=readInput();
    if(input&(PAD_CIRCLE|PAD_TRIANGLE))break;
    if(input&(PAD_LEFT|PAD_UP))transfer.confirm=0;
    else if(input&(PAD_RIGHT|PAD_DOWN))transfer.confirm=1;
    else if(input&PAD_CROSS) {
      if(!transfer.confirm)break;
      error=saveTransferRun(&transfer,&check);
      if(!error) {
        transfer.state=TRANSFER_COMPLETE;
        do saveTransferDraw(&transfer);
        while(!(readInput()&(PAD_CIRCLE|PAD_TRIANGLE|PAD_CROSS)));
      }
      break;
    }
  }
  if(ps1)saveSpriteFree();
  else saveModelFree();
  if(error && physical)ps1Action("Copy to physical card","",error,(const char *const[]){"Back"},1,0);
  else if(error)ps1Message(error);
}
