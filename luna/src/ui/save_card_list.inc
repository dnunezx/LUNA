// The carousel and copy picker share a read-only inventory. No folders are
// created during discovery. Opening a card still rechecks it against storage.
#include <io_common.h>

typedef struct {
  SaveCard card;
  char name[96],drive[48];
  unsigned bytes,freeKB,saves;
  int recovery,checked;
  const char *error;
} VmcItem;

typedef struct {
  VmcItem items[BROWSER_MAX_ENTRIES];
  int total,first,count,truncated;
} VmcCatalog;

typedef struct {
  char path[256],drive[48];
  int platform,defaults;
  size_t prefix;
} VmcFolder;

static VmcItem *vmcCatalogAt(VmcCatalog *catalog,int index) {
  if(!catalog || index<0 || index>=catalog->count)return NULL;
  return &catalog->items[catalog->first+index];
}

static void vmcCatalogFilter(VmcCatalog *catalog,int platform) {
  // vmcItemOrder groups each platform into one contiguous range.
  int first=0,end=catalog->total;
  if(platform) {
    while(first<end && catalog->items[first].card.platform!=platform)first++;
    while(end>first && catalog->items[end-1].card.platform!=platform)end--;
  }
  catalog->first=first;
  catalog->count=end-first;
}

static const char *vmcCatalogStats(VmcItem *item) {
  if(!item)return "No memory card selected.";
  if(item->checked)return item->error;
  item->checked=1;
  SaveList *list=malloc(sizeof(*list));
  if(!list)return item->error="Not enough memory to browse saves.";
  item->error=saveVmcList(&item->card,list);
  if(!item->error) {
    item->saves=list->count;
    item->freeKB=list->freeKB;
  }
  free(list);
  return item->error;
}

static int vmcItemOrder(const void *left,const void *right) {
  const VmcItem *a=left,*b=right;
  if(a->card.platform!=b->card.platform)return b->card.platform-a->card.platform;
  int order=strcasecmp(a->name,b->name);
  return order?order:strcasecmp(a->card.path,b->card.path);
}

static void vmcDriveLabel(const char *path,char out[48]) {
  size_t length=strlen(path);
  while(length && path[length-1]=='/')--length;
  const char *label="";
  for(int i=0;i<MAX_DEVICES;i++) {
    const char *mount=storageVMCRoot(&deviceModeMap[i]);
    if(!mount || strncasecmp(path,mount,length) || (mount[length] && mount[length]!='/'))continue;
    switch(deviceModeMap[i].mode) {
      case MODE_ATA: label="ATA HDD";break;
      case MODE_HDL: label="APA";break;
      case MODE_USB: label="USB";break;
      case MODE_ILINK: label="iLink";break;
      case MODE_MX4SIO: label="MX4SIO";break;
      default:break;
    }
    break;
  }
  snprintf(out,48,"%s%s%.*s",label,*label?" ":"",(int)length,path);
}

// Fold pending replacement names onto the working image even if the image is
// missing. Never expose an old image, backup or draft as a separate target.
static void vmcItemAdd(VmcCatalog *catalog,const VmcFolder *folder,int first,
                       char *path,unsigned bytes) {
  int ps1=folder->platform==LUNA_VMC_PS1,sidecar=0;
  const char *filename=strrchr(path,'/')+1;
  char *ext=strrchr(filename,'.');
  if(ext)for(int i=1;i<(ps1?9:4);i++) {
    if(strcasecmp(ext,lunaVmcRecoverySuffixes[i]))continue;
    *ext=0;
    sidecar=i;
    ext=strrchr(filename,'.');
    break;
  }
  if(strstr(path,".backup-") || strstr(path,".luna-"))return;
  if(folder->defaults) {
    if(strcasecmp(filename,"card0") && strcasecmp(filename,"card1"))return;
  } else {
    if(!ext || ext==filename)return;
    if(strcasecmp(ext,".vmc") && (ps1 || (strcasecmp(ext,".bin") &&
        strcasecmp(ext,".ps2") && strcasecmp(ext,".mc2"))))return;
  }
  int index=first;
  while(index<catalog->total && strcasecmp(catalog->items[index].card.path,path))index++;
  if(index==BROWSER_MAX_ENTRIES){catalog->truncated=1;return;}
  VmcItem *item=&catalog->items[index];
  if(index==catalog->total) {
    ++catalog->total;
    item->card.platform=folder->platform;
    item->card.port=-1;
    strcpy(item->card.path,path);
    strcpy(item->drive,folder->drive);
    if(folder->defaults)
      snprintf(item->name,sizeof(item->name),"%s %d",lunaText("Default shared card"),filename[4]-'0'+1);
    else {
      const char *relative=path+folder->prefix;
      size_t length=ext-relative;
      if(length>=sizeof(item->name))relative=filename;
      snprintf(item->name,sizeof(item->name),"%.*s",(int)(ext-relative),relative);
    }
  }
  if(!sidecar)item->bytes=bytes;
  // A previous PS1 image is normal after a successful save. lunaVmcReady
  // validates its header along with the working card before use.
  else if(sidecar!=4 || bytes!=131072)item->recovery=1;
}

static int vmcItemDestination(const VmcItem *item,const SaveCard *from) {
  if(item->recovery || item->card.platform!=from->platform ||
     (from->port<0 && !strcasecmp(item->card.path,from->path)))return 0;
  unsigned bytes=item->bytes;
  if(from->platform==LUNA_VMC_PS1) {
    if(bytes!=131072)return 0;
  } else if(bytes<8*1024*1024 || bytes>64*1024*1024 || (bytes&(bytes-1)))return 0;
  return saveDestinationAllowed(item->card.platform,item->card.path);
}

// Visit top-level roots before descending. Use one directory handle at a time
// and consume the size/type provided by Dread without an extra RPC per file.
static VmcCatalog *vmcCatalogOpen(const SaveCard *from) {
  enum { FOLDER_LIMIT=512, ENTRY_LIMIT=4096 };
  VmcCatalog *catalog=calloc(1,sizeof(*catalog));
  VmcFolder *folders=calloc(FOLDER_LIMIT,sizeof(*folders));
  BrowserRoot *roots=calloc(BROWSER_MAX_ROOTS,sizeof(*roots));
  if(!catalog || !folders || !roots) {
    free(roots);free(folders);free(catalog);return NULL;
  }
  int queued=0;
  for(int platform=LUNA_VMC_PS2;platform>=LUNA_VMC_PS1;--platform) {
#ifndef LUNA_ENABLE_PSXCORE
    if(platform==LUNA_VMC_PS1)continue;
#endif
    if(from && from->platform!=platform)continue;
    int count=vmcCollectRoots(platform,roots);
    for(int i=0;i<count;i++) {
      for(int shared=0;shared<=(platform==LUNA_VMC_PS1);shared++) {
        const char *base=platform==LUNA_VMC_PS2?"VMC":shared?"POPS/ps1emu":"POPS/CARDS";
        if(queued==FOLDER_LIMIT){catalog->truncated=1;break;}
        VmcFolder *folder=&folders[queued];
        if(!joinPath(folder->path,sizeof(folder->path),roots[i].path,base)) {
          catalog->truncated=1;continue;
        }
        int duplicate=0;
        for(int j=0;j<queued;j++)if(!strcasecmp(folders[j].path,folder->path)){duplicate=1;break;}
        if(duplicate)continue;
        folder->platform=platform;folder->defaults=shared;
        folder->prefix=strlen(folder->path)+1;
        vmcDriveLabel(roots[i].path,folder->drive);
        ++queued;
      }
    }
  }
  free(roots);
  int visited=0;
  for(int i=0;i<queued;i++) {
    VmcFolder *folder=&folders[i];
    int fd=fileXioDopen(folder->path);
    if(fd<0)continue;
    int first=catalog->total,pending=0,result;
    iox_dirent_t entry={0};
    while((result=fileXioDread(fd,&entry))>0) {
      if(++visited>ENTRY_LIMIT){catalog->truncated=1;break;}
      if(!memchr(entry.name,0,sizeof(entry.name)) || !entry.name[0] ||
         !strcmp(entry.name,".") || !strcmp(entry.name,"..") || strpbrk(entry.name,"/:\\"))continue;
      char path[256];
      if(!joinPath(path,sizeof(path),folder->path,entry.name)){catalog->truncated=1;continue;}
      if(FIO_S_ISDIR(entry.stat.mode)) {
        if(folder->defaults)continue;
        if(queued==FOLDER_LIMIT){catalog->truncated=1;continue;}
        folders[queued]=*folder;
        strcpy(folders[queued++].path,path);
      } else if(FIO_S_ISREG(entry.stat.mode) && !entry.stat.hisize) {
        if(folder->platform==LUNA_VMC_PS1 &&
           (!strcasecmp(entry.name,"cards.pending") || !strcasecmp(entry.name,"cards.pending.new")))
          pending=1;
        else vmcItemAdd(catalog,folder,first,path,entry.stat.size);
      }
    }
    if(fileXioDclose(fd)<0 || result<0)catalog->truncated=1;
    for(int j=first;j<catalog->total;j++)
      if(pending || !catalog->items[j].bytes)catalog->items[j].recovery=1;
    if(visited>ENTRY_LIMIT || catalog->total==BROWSER_MAX_ENTRIES) {
      if(i+1<queued)catalog->truncated=1;
      break;
    }
  }
  free(folders);
  if(from) {
    int kept=0;
    for(int i=0;i<catalog->total;i++)
      if(vmcItemDestination(&catalog->items[i],from))catalog->items[kept++]=catalog->items[i];
    catalog->total=kept;
  }
  qsort(catalog->items,catalog->total,sizeof(*catalog->items),vmcItemOrder);
  return catalog;
}
