#include "apps.h"
#include "launcher_data.h"
#include "options.h"
#include <errno.h>
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>

static char appDirectory[PATH_MAX+1];
static const char *appConfigPrefix;
static int fieldValid(const char *text,int required) {
  if(!text || (required && !*text))return 0;
  for(const unsigned char *p=(const unsigned char *)text;*p;p++)if(*p<32 || *p==127)return 0;
  return 1;
}
void lunaAppsConfigure(const char *directory) {
  appDirectory[0]=0;
  if(!directory || !*directory || strlen(directory)>PATH_MAX)return;
  snprintf(appDirectory,sizeof(appDirectory),"%s",directory);
  size_t length=strlen(appDirectory);
  while(length>1 && appDirectory[length-1]=='/')appDirectory[--length]=0;
  // Relative ELF paths remain rooted at the launcher, even for DATA/apps.cfg.
  appConfigPrefix=launcherDataPrefix(appDirectory,"apps.cfg",".tmp");
}
static int lunaAppsLauncherOnMmce(void) {
  return !strncmp(appDirectory,"mmce0:",6) || !strncmp(appDirectory,"mmce1:",6);
}
static int appWildcard(const char *path,const char **device,const char **tail) {
  int units;
  if(!strncmp(path,"mass:",5)){*device="mass";*tail=path+5;units=10;}
  else if(!strncmp(path,"mass?:",6)){*device="mass";*tail=path+6;units=10;}
  else if(!strncmp(path,"mc:",3)){*device="mc";*tail=path+3;units=2;}
  else if(!strncmp(path,"mc?:",4)){*device="mc";*tail=path+4;units=2;}
  else return 0;
  if(**tail=='/')++*tail;
  return units;
}
static int findAppUnit(const char *device,const char *tail,int units,char *result,size_t size,
                       const LunaAppDiscovery *discovery) {
  for(int i=0;i<units;i++) {
    if(discovery && discovery->cancelled)return -ECANCELED;
    int length=snprintf(result,size,"%s%d:/%s",device,i,tail);
    if(length<0 || (size_t)length>=size)return -ENAMETOOLONG;
    FILE *file=fopen(result,"rb");
    if(file && !fclose(file))return i;
  }
  if(size)result[0]=0;
  return -ENOENT;
}
int lunaAppsResolve(const char *path,char *result,size_t size) {
  if(!path || !*path)return -EINVAL;
  const char *device,*tail;
  int units=appWildcard(path,&device,&tail);
  if(units) {
    int unit=findAppUnit(device,tail,units,result,size,NULL);
    return unit<0?unit:0;
  }
  const char *colon=strchr(path,':');
  int length=colon?snprintf(result,size,"%.*s:%s%s",(int)(colon-path),path,
      colon[1]=='/'?"":"/",colon+1):
      appDirectory[0]?snprintf(result,size,"%s/%s",appDirectory,path):-1;
  return length<0 || (size_t)length>=size?-ENAMETOOLONG:0;
}
int lunaAppsStorePath(const char *path,char *result,size_t size) {
  if(!fieldValid(path,1))return -EINVAL;
  size_t length=strlen(appDirectory);
  if(length && !strncmp(path,appDirectory,length) && path[length]=='/')path+=length+1;
  int written=snprintf(result,size,"%s",path);
  return written<0 || (size_t)written>=size?-ENAMETOOLONG:0;
}
static int configPath(char *path,size_t size,int temporary) {
  if(!appDirectory[0])return -EROFS;
  if(!appConfigPrefix)return -EIO;
  int length=snprintf(path,size,"%s/%sapps.cfg%s",appDirectory,appConfigPrefix,temporary?".tmp":"");
  return length<0 || (size_t)length>=size?-ENAMETOOLONG:0;
}
static int appRecordMissing(const char *path) {
  // libc can hide the driver error, and FatFs directory EOF can hide a read
  // failure. Only the raw metadata lookup can confirm absence on these drives.
  iox_stat_t info;
  int result=fileXioGetStat(path,&info);
  if(!strncmp(path,"mass",4) && path[4]>='0' && path[4]<='9' && path[5]==':')
    return result==-4 || result==-5; // FatFs FR_NO_FILE and FR_NO_PATH.
  return result==-ENOENT;
}
static int mmceAppRecordsMissing(const char *path,const char *stage) {
  iox_stat_t info;
  int primary=path?fileXioGetStat(path,&info):-ENOENT;
  if(primary!=-ENOENT && primary!=-1)return 0;
  int temporary=fileXioGetStat(stage,&info);
  if(temporary!=-ENOENT && temporary!=-1)return 0;
  if(primary==-ENOENT && temporary==-ENOENT)return 1;

  // MMCE uses -1 for both absence and I/O errors. Confirm the failed opens
  // in one complete directory listing before writing.
  const char *directory=appDirectory;
  char root[]="mmce0:/";
  if(!appDirectory[6]) {
    root[4]=appDirectory[4];
    directory=root;
  }
  int fd=fileXioDopen(directory);
  if(fd<0)return 0;
  iox_dirent_t entry;
  int result;
  while((result=fileXioDread(fd,&entry))>0) {
    if((path && !strcasecmp(entry.name,"apps.cfg")) || !strcasecmp(entry.name,"apps.cfg.tmp"))
      break;
  }
  return fileXioDclose(fd)>=0 && result==0;
}
static int appLine(FILE *file,char *line,size_t size) {
  if(!fgets(line,size,file))return 0;
  size_t length=strlen(line);
  if(!length || line[length-1]!='\n')return -1;
  line[--length]=0;
  if(length && line[length-1]=='\r')line[--length]=0;
  return 1;
}
static int readApps(const char *path,LunaApps *apps,const LunaAppDiscovery *discovery) {
  if(discovery->cancelled)return -ECANCELED;
  FILE *file=fopen(path,"rb");
  if(!file)return -ENOENT; // The write path verifies this failed open.
  const size_t capacity=PATH_MAX+LUNA_APP_NAME+LUNA_APP_ARGUMENT+12;
  char *line=malloc(capacity);
  if(!line){fclose(file);return -ENOMEM;}
  int error=-EINVAL,count=0;
  if(appLine(file,line,capacity)!=1)goto done;
  const int version=!strcmp(line,"LUNA_APPS_2")?2:!strcmp(line,"LUNA_APPS_1")?1:0;
  if(!version)goto done;
  while(!discovery->cancelled && appLine(file,line,capacity)==1) {
    if(!strcmp(line,"END")) {
      if(!discovery->cancelled && fgetc(file)==EOF && !ferror(file)) {
        apps->count=count;apps->hasConfig=1;error=0;
      }
      break;
    }
    if(!line[0] || count>=LUNA_APP_LIMIT)break;
    char *elf=strchr(line,'\t');if(!elf)break;*elf++=0;
    char *argument=version==2?strchr(elf,'\t'):NULL;
    if(version==2 && !argument)break;
    if(argument)*argument++=0;
    if(strlen(line)>LUNA_APP_NAME || strlen(elf)>PATH_MAX ||
       !fieldValid(line,1) || !fieldValid(elf,1) ||
       (argument && (strlen(argument)>LUNA_APP_ARGUMENT || !fieldValid(argument,0))))break;
    LunaApp *app=&apps->items[count++];
    strcpy(app->name,line);strcpy(app->elf,elf);
    if(argument)strcpy(app->argument,argument);
  }
done:
  if(ferror(file))error=-EIO;
  free(line);if(fclose(file))error=-EIO;
  return discovery->cancelled?-ECANCELED:error;
}
int lunaAppsLoad(LunaApps *apps,const LunaAppDiscovery *discovery) {
  memset(apps,0,sizeof(*apps));
  char path[PATH_MAX+16];int error=configPath(path,sizeof(path),1);
  if(error)return error;
  int temporary=readApps(path,apps,discovery);
  if(!temporary)return 0;
  memset(apps,0,sizeof(*apps));
  if(temporary==-ECANCELED)return temporary;
  configPath(path,sizeof(path),0);
  error=readApps(path,apps,discovery);
  if(!error) {
    // A primary can be used while the recovery file is inaccessible.
    apps->checkStage=temporary!=-EINVAL;
    return 0;
  }
  memset(apps,0,sizeof(*apps));
  if(error==-ECANCELED)return error;
  if(error==-ENOMEM || temporary==-ENOMEM)return -ENOMEM;
  if(error==-ENOENT)return temporary==-ENOENT?0:temporary;
  return error;
}
int lunaAppsSave(LunaApps *apps) {
  // OPL discovery may be used after an unreadable saved list. Allow browsing
  // and launching, but never overwrite that list with the fallback results.
  if(apps->saveError)return apps->saveError;
  if(apps->count<0 || apps->count>LUNA_APP_LIMIT)return -EINVAL;
  for(int i=0;i<apps->count;i++)if(strnlen(apps->items[i].name,sizeof(apps->items[i].name))>LUNA_APP_NAME ||
      strnlen(apps->items[i].elf,sizeof(apps->items[i].elf))>PATH_MAX ||
      strnlen(apps->items[i].argument,sizeof(apps->items[i].argument))>LUNA_APP_ARGUMENT ||
      !fieldValid(apps->items[i].name,1) || !fieldValid(apps->items[i].elf,1) ||
      !fieldValid(apps->items[i].argument,0))return -EINVAL;
  char path[PATH_MAX+16],stage[PATH_MAX+16];
  int error=configPath(path,sizeof(path),0);if(error)return error;
  error=configPath(stage,sizeof(stage),1);if(error)return error;
  if(prepareLauncherData(path))return -EIO;
  if(!apps->hasConfig || apps->checkStage) {
    const char *primary=apps->hasConfig?NULL:path;
    int missing=lunaAppsLauncherOnMmce()?mmceAppRecordsMissing(primary,stage):
        (!primary || appRecordMissing(primary)) && appRecordMissing(stage);
    if(!missing)return -EIO;
  }
  FILE *file=fopen(stage,"wb");if(!file)return -EIO;
  int failed=fputs("LUNA_APPS_2\n",file)<0;
  for(int i=0;i<apps->count && !failed;i++) {
    const LunaApp *app=&apps->items[i];
    failed=fprintf(file,"%s\t%s\t%s\n",app->name,app->elf,app->argument)<0;
  }
  if(!failed)failed=fputs("END\n",file)<0;
  if(fclose(file))failed=1;
  if(failed){remove(stage);return -EIO;}
  error=commitConfigFile(stage,path);
  if(!error) {
    apps->hasConfig=1;
    apps->checkStage=0;
  }
  return error;
}
static char *appTrim(char *text) {
  while(isspace((unsigned char)*text))text++;
  size_t length=strlen(text);
  while(length && isspace((unsigned char)text[length-1]))text[--length]=0;
  return text;
}
static int appAlreadyListed(const LunaApps *apps,int count,const LunaApp *candidate,
                            LunaAppDiscovery *discovery);
int lunaAppsImportOPL(LunaApps *apps,const char *path,LunaAppDiscovery *discovery) {
  if(discovery->cancelled)return -ECANCELED;
  FILE *file=fopen(path,"rb");if(!file)return 0;
  const size_t capacity=PATH_MAX+LUNA_APP_NAME+16;
  char *line=malloc(capacity);LunaApp *candidate=malloc(sizeof(*candidate));
  if(!line || !candidate){free(line);free(candidate);fclose(file);return -ENOMEM;}
  int initial=apps->count,first=1;
  while(!discovery->cancelled && apps->count<LUNA_APP_LIMIT && fgets(line,capacity,file)) {
    size_t length=strlen(line);
    if(length && line[length-1]!='\n' && !feof(file)) {
      int c;while(!discovery->cancelled && (c=fgetc(file))!=EOF && c!='\n'){}continue;
    }
    char *name=line;
    if(first && length>=3 && !memcmp(name,"\xef\xbb\xbf",3))name+=3;
    first=0;name=appTrim(name);
    if(!*name || *name=='#' || *name==';')continue;
    char *elf=strchr(name,'=');if(!elf)continue;*elf++=0;
    name=appTrim(name);elf=appTrim(elf);
    if(!fieldValid(name,1) || strlen(name)>LUNA_APP_NAME ||
        !fieldValid(elf,1) || strlen(elf)>PATH_MAX || !strchr(elf,':'))continue;
    const char *ext=strrchr(elf,'.');if(!ext || strcasecmp(ext,".elf"))continue;
    memset(candidate,0,sizeof(*candidate));strcpy(candidate->name,name);
    // Keep wildcard paths portable; resolve them at launch, as OPL does.
    if(lunaAppsStorePath(elf,candidate->elf,sizeof(candidate->elf)))continue;
    int duplicate=-1;
    for(int i=initial;i<apps->count;i++)
      if(!strcmp(apps->items[i].name,name)){duplicate=i;break;}
    if(initial && appAlreadyListed(apps,initial,candidate,discovery)) {
      // The last definition of an OPL name wins even when already saved.
      if(duplicate>=0) {
        memmove(&apps->items[duplicate],&apps->items[duplicate+1],
                (apps->count-duplicate-1)*sizeof(LunaApp));
        apps->count--;
      }
      continue;
    }
    if(duplicate>=0)apps->items[duplicate]=*candidate;
    else apps->items[apps->count++]=*candidate;
  }
  int error=ferror(file);if(fclose(file))error=1;
  free(line);free(candidate);
  if(discovery->cancelled){apps->count=initial;return -ECANCELED;}
  if(error){apps->count=initial;return 0;}
  return 1;
}
static int readAppTitle(const char *directory,LunaApp *app,const LunaAppDiscovery *discovery) {
  char path[PATH_MAX+1],line[PATH_MAX+LUNA_APP_NAME+16],boot[PATH_MAX+1]="";
  int length=snprintf(path,sizeof(path),"%s/title.cfg",directory);
  if(length<0 || (size_t)length>=sizeof(path))return 0;
  FILE *file=fopen(path,"rb");if(!file)return 0;
  memset(app,0,sizeof(*app));int valid=1,first=1;
  while(!discovery->cancelled && fgets(line,sizeof(line),file)) {
    size_t bytes=strlen(line);
    if(!bytes || (line[bytes-1]!='\n' && !feof(file))){valid=0;break;}
    char *key=line;
    if(first && bytes>=3 && !memcmp(key,"\xef\xbb\xbf",3))key+=3;
    first=0;key=appTrim(key);
    if(!key[0] || key[0]=='#' || key[0]==';')continue;
    char *value=strchr(key,'=');if(!value)continue;*value++=0;
    key=appTrim(key);value=appTrim(value);
    char *out=NULL;size_t capacity=0;
    if(!strcmp(key,"title")){out=app->name;capacity=sizeof(app->name);}
    else if(!strcmp(key,"boot")){out=boot;capacity=sizeof(boot);}
    else if(!strcmp(key,"argv1")){out=app->argument;capacity=sizeof(app->argument);}
    if(out) {
      if(strlen(value)>=capacity || !fieldValid(value,0)){valid=0;break;}
      strcpy(out,value);
    }
  }
  if(ferror(file))valid=0;
  if(fclose(file))valid=0;
  // OPL boot paths are relative to their app folder. Do not escape it.
  if(discovery->cancelled || !valid || !app->name[0] || !boot[0] || strchr(boot,':') ||
      boot[0]=='/' || strchr(boot,'\\'))return 0;
  for(const char *part=boot;part && *part;) {
    const char *slash=strchr(part,'/');size_t n=slash?(size_t)(slash-part):strlen(part);
    if(!n || (n==2 && !memcmp(part,"..",2)))return 0;
    part=slash?slash+1:NULL;
  }
  const char *ext=strrchr(boot,'.');if(!ext || strcasecmp(ext,".elf"))return 0;
  length=snprintf(path,sizeof(path),"%s/%s",directory,boot);
  if(length<0 || (size_t)length>=sizeof(path) ||
      lunaAppsStorePath(path,app->elf,sizeof(app->elf)))return 0;
  return 1;
}
static int discoveredPathMatches(const char *stored,const char *candidatePath,
                                 signed char *cachedUnit,const LunaAppDiscovery *discovery) {
  char resolved[PATH_MAX+1];
  const char *device,*tail;
  int units=appWildcard(stored,&device,&tail);
  if(!units)return !lunaAppsResolve(stored,resolved,sizeof(resolved)) &&
      !strcasecmp(resolved,candidatePath);

  // An unrelated wildcard can never be a duplicate. Resolve matching paths
  // at most once, retaining the launcher's lowest-unit precedence.
  size_t deviceLength=strlen(device);
  if(strncasecmp(candidatePath,device,deviceLength))return 0;
  int candidateUnit=candidatePath[deviceLength]-'0';
  if(candidateUnit<0 || candidateUnit>=units || candidatePath[deviceLength+1]!=':' ||
     candidatePath[deviceLength+2]!='/' || strcasecmp(candidatePath+deviceLength+3,tail))return 0;
  if(!*cachedUnit) {
    int found=findAppUnit(device,tail,units,resolved,sizeof(resolved),discovery);
    *cachedUnit=found<0?-1:found+1;
  }
  return *cachedUnit==candidateUnit+1;
}
static int appAlreadyListed(const LunaApps *apps,int count,const LunaApp *candidate,
                            LunaAppDiscovery *discovery) {
  char path[PATH_MAX+1];
  const char *device,*tail;
  int wildcard=appWildcard(candidate->elf,&device,&tail);
  int resolved=!wildcard && !lunaAppsResolve(candidate->elf,path,sizeof(path));
  signed char unit=0;
  for(int i=0;i<count && !discovery->cancelled;i++) {
    const LunaApp *stored=&apps->items[i];
    if(strcmp(stored->argument,candidate->argument))continue;
    if(!strcasecmp(stored->elf,candidate->elf))return 1;
    if(resolved && discoveredPathMatches(stored->elf,path,&discovery->wildcardUnits[i],discovery))
      return 1;
    // A rescan may import an OPL wildcard for a previously added explicit path.
    if(wildcard && !appWildcard(stored->elf,&device,&tail) &&
        !lunaAppsResolve(stored->elf,path,sizeof(path)) &&
        discoveredPathMatches(candidate->elf,path,&unit,discovery))return 1;
  }
  return 0;
}
int lunaAppsScan(LunaApps *apps,const char *directory,LunaAppScanMode mode,LunaAppDiscovery *discovery) {
  if(discovery->cancelled)return -ECANCELED;
  if(!directory || !*directory || apps->count>=LUNA_APP_LIMIT)return 0;
  DIR *scan=opendir(directory);if(!scan)return 0;
  LunaApp *candidate=malloc(sizeof(*candidate));
  if(!candidate){closedir(scan);return -ENOMEM;}
  struct dirent *entry;int initial=apps->count,error=0;
  while(!discovery->cancelled && apps->count<LUNA_APP_LIMIT && (entry=readdir(scan))) {
    if(!strcmp(entry->d_name,".") || !strcmp(entry->d_name,"..") ||
        (mode==APP_SCAN_CARD_ROOT && !strchr(entry->d_name,'_')))continue;
    char path[PATH_MAX+1];
    int length=snprintf(path,sizeof(path),"%s%s%s",directory,
        directory[strlen(directory)-1]=='/'?"":"/",entry->d_name);
    if(length<0 || (size_t)length>=sizeof(path))continue;
    const char *ext=strrchr(entry->d_name,'.');
    if((mode==APP_SCAN_APPS || mode==APP_SCAN_ELFS) && entry->d_type!=DT_DIR &&
        ext && ext!=entry->d_name && !strcasecmp(ext,".elf")) {
      memset(candidate,0,sizeof(*candidate));
      if(lunaAppsStorePath(path,candidate->elf,sizeof(candidate->elf)))continue;
      lunaAppSuggestName(path,candidate->name,sizeof(candidate->name));
      if(!fieldValid(candidate->name,1))continue;
    } else {
      if(mode==APP_SCAN_ELFS || entry->d_type==DT_REG)continue;
      if(!readAppTitle(path,candidate,discovery)) {
        // Look only one level below APPS. A configured app owns its helpers.
        if(mode==APP_SCAN_APPS) {
          int result=lunaAppsScan(apps,path,APP_SCAN_ELFS,discovery);
          if(result<0){error=result;break;}
        }
        continue;
      }
    }
    if(!appAlreadyListed(apps,apps->count,candidate,discovery) && !discovery->cancelled)
      apps->items[apps->count++]=*candidate;
  }
  free(candidate);closedir(scan);
  return discovery->cancelled?-ECANCELED:error?error:apps->count-initial;
}
void lunaAppSuggestName(const char *path,char *name,size_t size) {
  const char *base=strrchr(path,'/');base=base?base+1:path;
  size_t length=strlen(base);if(length>4 && !strcasecmp(base+length-4,".elf"))length-=4;
  if((length==4 && !strncasecmp(base,"BOOT",4)) || (length==3 && !strncasecmp(base,"APP",3))) {
    if(base>path) {
      const char *end=base-1,*start=end;
      while(start>path && start[-1]!='/' && start[-1]!=':')start--;
      if(end>start){base=start;length=(size_t)(end-start);}
    }
  }
  if(length>=size)length=size-1;
  // Do not split a UTF-8 code point at the end of a suggested name.
  while(length && ((unsigned char)base[length]&0xc0)==0x80)length--;
  memcpy(name,base,length);name[length]=0;
}
int lunaAppsAdd(LunaApps *apps,const char *path,const char *name) {
  if(!fieldValid(name,1) || strlen(name)>LUNA_APP_NAME)return -EINVAL;
  char stored[PATH_MAX+1];int error=lunaAppsStorePath(path,stored,sizeof(stored));if(error)return error;
  for(int i=0;i<apps->count;i++) {
    LunaApp *found=&apps->items[i];
    if(strcmp(found->elf,stored))continue;
    if(apps->hasConfig)return -EEXIST;
    // First-run discovery may have found the selected ELF before Add to Apps.
    // Persist the user's name without losing the discovered launch argument.
    char original[LUNA_APP_NAME+1];
    strcpy(original,found->name);
    strcpy(found->name,name);
    error=lunaAppsSave(apps);
    if(error)strcpy(found->name,original);
    return error;
  }
  if(apps->count>=LUNA_APP_LIMIT)return -ENOSPC;
  LunaApp *app=&apps->items[apps->count];memset(app,0,sizeof(*app));
  strcpy(app->name,name);strcpy(app->elf,stored);apps->count++;
  error=lunaAppsSave(apps);if(error){apps->count--;memset(app,0,sizeof(*app));}
  return error;
}
