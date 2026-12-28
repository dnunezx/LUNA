// LUNA card management. Reopened byte comparisons verify all copied data.
#include "vmc_storage.h"
#include "vmc_create.h"
#include <errno.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <timer.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <io_common.h>

const char *const lunaVmcRecoverySuffixes[LUNA_VMC_SUFFIX_COUNT] = {
  "", ".luna-new", ".luna-old", ".luna-recover",
  ".prev", ".bak", ".new", ".recover", ".recovery-old"
};
static int statCard(const char *path, iox_stat_t *st) { return fileXioGetStat(path, st); }
static int absentCard(const char *path, int result) {
  if (!strncmp(path, "mass", 4) && path[4] >= '0' && path[4] <= '9' && path[5] == ':')
    return result == -4 || result == -5;
  return result == -ENOENT;
}
static int pathFree(const char *path) {
  iox_stat_t st; return absentCard(path, statCard(path, &st));
}
static int cardPath(char out[LUNA_VMC_PATH], const char *path, const char *suffix) {
  int n = snprintf(out, LUNA_VMC_PATH, "%s%s", path, suffix);
  return n > 0 && n < LUNA_VMC_PATH;
}
static int ioAll(int fd, void *buffer, unsigned size, int writing) {
  unsigned done = 0;
  while (done < size) {
    // Match the 4 KiB writes used by the card formatter. Keep the larger
    // sequential reads and progress updates independent of the IOP write size.
    unsigned take = size - done;
    if (writing && take > 4096) take = 4096;
    int n = writing ? fileXioWrite(fd, (char *)buffer + done, take) :
                      fileXioRead(fd, (char *)buffer + done, take);
    if (n <= 0 || (unsigned)n > take) return -1;
    done += n;
  }
  return 0;
}
static uint16_t card16(const unsigned char *p) { return p[0] | ((uint16_t)p[1] << 8); }
static uint32_t card32(const unsigned char *p) { return card16(p) | ((uint32_t)card16(p+2) << 16); }
const char *lunaVmcInspect(const char *path, int platform, LunaVmcInfo *info) {
  iox_stat_t st; unsigned char header[128];
  if (!path || statCard(path, &st) < 0 || !FIO_S_ISREG(st.mode) || st.hisize)
    return "The card is missing or cannot be read.";
  int fd = fileXioOpen(path, FIO_O_RDONLY, 0);
  if (fd < 0) return "Cannot open the memory card.";
  int bad = ioAll(fd, header, sizeof(header), 0);
  if (fileXioClose(fd) < 0) bad = 1;
  if (bad) return "Cannot read the memory card header.";
  if (platform == LUNA_VMC_PS1) {
    unsigned char sum = 0; for (unsigned i=0; i<127; ++i) sum ^= header[i];
    if (st.size != 131072 || header[0] != 'M' || header[1] != 'C' || sum != header[127])
      return "Choose a valid raw 128 KB PlayStation card.";
  } else if (platform == LUNA_VMC_PS2) {
    uint16_t page = card16(header+40), cluster = card16(header+42), block = card16(header+44);
    uint64_t bytes = (uint64_t)page * cluster * card32(header+48);
    if (memcmp(header, "Sony PS2 Memory Card Format ", 28) || page != 512 || cluster != 2 ||
        block < 16 || block > 64 || (block & (block-1)) || bytes < 8*1024*1024 ||
        bytes > 64*1024*1024 || (bytes & (bytes-1)) || bytes != st.size || (bytes/512)%block)
      return "Choose a valid raw 8, 16, 32 or 64 MB PlayStation 2 card.";
  } else return "Unknown memory card format.";
  if (info) info->bytes = st.size;
  return NULL;
}
const char *lunaVmcCheckReplacement(const char *path) {
  char candidate[LUNA_VMC_PATH];
  for (unsigned i=1; i<LUNA_VMC_PREV; ++i) {
    if (!cardPath(candidate, path, lunaVmcRecoverySuffixes[i])) return "The card path is too long.";
    if (!pathFree(candidate)) return "This card needs recovery before it can be used.";
  }
  return NULL;
}
static const char *checkCardFiles(const char *path, int platform, int creating) {
  const char *error = lunaVmcCheckReplacement(path);
  if (error) return error;
  if (platform == LUNA_VMC_PS1) {
    char candidate[LUNA_VMC_PATH];
    for (unsigned i=LUNA_VMC_PREV+1; i<LUNA_VMC_SUFFIX_COUNT; ++i) {
      if (!cardPath(candidate,path,lunaVmcRecoverySuffixes[i]) || !pathFree(candidate)) return "This PS1 card needs recovery.";
    }
    // A valid .prev is normal beside a working card, never beside a new one.
    if(!cardPath(candidate,path,lunaVmcRecoverySuffixes[LUNA_VMC_PREV]))return "The card path is too long.";
    if(!pathFree(candidate) && (creating || lunaVmcInspect(candidate,platform,NULL)))return "The previous PS1 save needs recovery.";
    if(strlen(path)>=sizeof(candidate))return "The card path is too long.";
    snprintf(candidate,sizeof(candidate),"%s",path);
    char *slash=strrchr(candidate,'/');
    if(slash) {
      *slash=0;char journal[LUNA_VMC_PATH];
      if(!cardPath(journal,candidate,"/cards.pending") || !pathFree(journal) ||
         !cardPath(journal,candidate,"/cards.pending.new") || !pathFree(journal))return "This PS1 card pair needs recovery.";
    }
  }
  return NULL;
}
const char *lunaVmcReady(const char *path, int platform) {
  const char *error = checkCardFiles(path, platform, 0);
  return error ? error : lunaVmcInspect(path, platform, NULL);
}
static int unchangedCard(const char *path, const iox_stat_t *stamp) {
  iox_stat_t now;
  return statCard(path,&now)>=0 && FIO_S_ISREG(now.mode) && !now.hisize &&
         now.size==stamp->size && !memcmp(now.mtime,stamp->mtime,sizeof(now.mtime));
}
/* Only disposable copies have an owner on the same medium. Recovery stages
 * must survive interrupted copies. Never infer ownership from a suffix. */
static const char *copyCardBytes(const char *source, const char *destination,
                                 LunaVmcProgress progress, const char *owner) {
  iox_stat_t before, after;
  if (!pathFree(destination)) return "The destination exists or cannot be checked.";
  if (statCard(source,&before)<0 || !FIO_S_ISREG(before.mode) || before.hisize || before.size>64*1024*1024)
    return "Cannot read this card candidate.";
  iox_stat_t original;
  int separateOwner=owner && strcmp(owner,source);
  if (separateOwner && (statCard(owner,&original)<0 || !FIO_S_ISREG(original.mode) ||
                        original.hisize || original.size!=before.size))
    return "The original card changed. Reopen the memory card.";
  // Keep fileXio DMA on complete cache lines without an unaligned prefix.
  enum { chunk=32768 };
  unsigned char *buffers=memalign(64,chunk*2);
  if (!buffers) return "Not enough memory to copy the card.";
  const char *error=NULL;
  int created=0,stamped=0;
  unsigned attempted=0;
  for(int verify=0;verify<2 && !error;verify++) {
    int in=fileXioOpen(source,FIO_O_RDONLY,0),out=-1;
    if(in<0) error="Could not open the original card for copying.";
    else {
      out=fileXioOpen(destination,verify?FIO_O_RDONLY:FIO_O_WRONLY|FIO_O_CREAT|FIO_O_EXCL,0666);
      if(out<0) error=verify?"Could not reopen the copy to verify it.":"Could not create the card copy.";
      else if(!verify)created=1;
    }
    for(unsigned done=0;!error && done<before.size;) {
      unsigned take=before.size-done;
      if(take>chunk)take=chunk;
      if(ioAll(in,buffers,take,0)) error="Could not read the original card during copying.";
      else if(!verify) {
        attempted=done+take;
        if(ioAll(out,buffers,take,1)) error="Could not write the card copy. The original is unchanged.";
      } else if(ioAll(out,buffers+chunk,take,0)) error="Could not read back the card copy.";
      else if(memcmp(buffers,buffers+chunk,take)) error="The copy differs from the original card.";
      if(error)break;
      done+=take;
      if(progress)progress(50*verify+(unsigned)((uint64_t)done*50/before.size));
    }
    unsigned char extra;
    if(!error && (fileXioRead(in,&extra,1)!=0 || (verify && fileXioRead(out,&extra,1)!=0)))
      error="Could not verify the end of the card data.";
    if(in>=0 && fileXioClose(in)<0 && !error)error="Could not close the original card.";
    if(out>=0 && fileXioClose(out)<0 && !error)error="Could not close the card copy.";
    if(!error && !verify) {
      stamped=statCard(destination,&after)>=0 && FIO_S_ISREG(after.mode) && !after.hisize;
      if(!stamped || after.size!=before.size)error="Could not verify the size of the card copy.";
    }
  }
  free(buffers);
  if(owner && created) {
    if(!unchangedCard(source,&before) || (separateOwner && !unchangedCard(owner,&original)) ||
       (stamped && !unchangedCard(destination,&after)))
      return "The card changed. Check the working copy before continuing.";
    if(error && (statCard(destination,&after)<0 || !FIO_S_ISREG(after.mode) || after.hisize ||
                 after.size>attempted || fileXioRemove(destination)<0))
      return "The copy failed and its working file could not be removed.";
  }
  return error;
}
const char *lunaVmcCopy(const char *source,const char *destination,int platform,LunaVmcProgress progress) {
  const char *error=lunaVmcReady(source,platform);if(error)return error;
  char stage[LUNA_VMC_PATH];
  if(!strcasecmp(source,destination) || !pathFree(destination))return "Choose a new destination filename.";
  error=checkCardFiles(destination,platform,1);if(error)return error;
  if(!cardPath(stage,destination,".luna-new"))return "The destination path is too long.";
  error=copyCardBytes(source,stage,progress,NULL);if(!error)error=lunaVmcInspect(stage,platform,NULL);
  if(error)return error;
  if(!pathFree(destination) || fileXioRename(stage,destination)<0)return "Cannot publish the verified card. Recover its staged copy.";
  return lunaVmcReady(destination,platform);
}
static const char *snapshotCard(const char *path,char out[LUNA_VMC_PATH],LunaVmcProgress progress) {
  static unsigned sequence;
  int n=snprintf(out,LUNA_VMC_PATH,"%s.backup-%llu-%u",path,(unsigned long long)GetTimerSystemTime(),++sequence);
  if(n<0 || (size_t)n+sizeof(".luna-recover")>LUNA_VMC_PATH)return "The backup path is too long.";
  return copyCardBytes(path,out,progress,path);
}
const char *lunaVmcBackup(const char *path,int platform,char out[LUNA_VMC_PATH],LunaVmcProgress progress) {
  const char *error=lunaVmcReady(path,platform);return error?error:snapshotCard(path,out,progress);
}
/* Exact card + suffix + decimal timer + '-' + decimal sequence. In
 * particular the old nested .luna-new form is never a private draft. */
static int privateName(const char *path,const char *file,const char *suffix) {
  size_t prefix=strlen(path),length=strlen(suffix);
  if(strncmp(file,path,prefix) || strncmp(file+prefix,suffix,length))return 0;
  const char *timer=file+prefix+length;
  size_t digits=strspn(timer,"0123456789");
  if(!digits || digits>20 || timer[digits]!='-')return 0;
  const char *sequence=timer+digits+1;
  digits=strspn(sequence,"0123456789");
  return digits && digits<=10 && !sequence[digits];
}
const char *lunaVmcCopyDraft(const char *source,const char *card,char out[LUNA_VMC_PATH],
                             int platform,LunaVmcProgress progress) {
  static unsigned sequence;
  if(strcmp(source,card) && !privateName(card,source,".backup-"))return "Invalid working copy source.";
  const char *error=lunaVmcReady(source,platform);
  if(error)return error;
  int n=snprintf(out,LUNA_VMC_PATH,"%s.luna-draft-%llu-%u",card,
                 (unsigned long long)GetTimerSystemTime(),++sequence);
  if(n<0 || (size_t)n+sizeof(".luna-recover")>LUNA_VMC_PATH)return "The working copy path is too long.";
  // This is already a private name. Never create a nested recovery stage.
  char candidate[LUNA_VMC_PATH];
  for(unsigned i=1;i<4;++i)
    if(!cardPath(candidate,out,lunaVmcRecoverySuffixes[i]) || !pathFree(candidate))
      return "The working copy needs recovery.";
  return copyCardBytes(source,out,progress,card);
}
void lunaVmcDiscardDraft(const char *card,const char *draft) {
  iox_stat_t original,copy;
  if(!privateName(card,draft,".luna-draft-") ||
     statCard(card,&original)<0 || !FIO_S_ISREG(original.mode) || original.hisize ||
     statCard(draft,&copy)<0 || !FIO_S_ISREG(copy.mode) || copy.hisize ||
     copy.size!=original.size)return;
  fileXioRemove(draft);
}
static const char *publishReplacement(const char *path,const char *stage,const char *old,int platform) {
  if(fileXioRename(path,old)<0 || fileXioRename(stage,path)<0)return "Replacement was interrupted. Open Recover before using this card.";
  const char *error=lunaVmcInspect(path,platform,NULL);if(error)return error;
  return fileXioRemove(old)<0?"The replacement needs recovery cleanup.":NULL;
}
const char *lunaVmcPublishDraft(const char *path,const char *draft,int platform) {
  char stage[LUNA_VMC_PATH],old[LUNA_VMC_PATH];
  if(!privateName(path,draft,".luna-draft-") ||
     !cardPath(stage,path,".luna-new") || !cardPath(old,path,".luna-old"))
    return "Invalid save destination.";
  const char *error=lunaVmcReady(path,platform);
  if(!error)error=lunaVmcInspect(draft,platform,NULL);
  if(error)return error;
  if(fileXioRename(draft,stage)<0)return "Could not stage the verified save. Original card retained.";
  return publishReplacement(path,stage,old,platform);
}
const char *lunaVmcReplace(const char *path,const char *source,int platform,LunaVmcProgress progress) {
  const char *error=lunaVmcReady(path,platform);if(!error)error=lunaVmcReady(source,platform);if(error)return error;
  if(!strcasecmp(path,source))return "Choose a different source card.";
  char backup[LUNA_VMC_PATH],stage[LUNA_VMC_PATH],old[LUNA_VMC_PATH];
  if(!cardPath(stage,path,".luna-new") || !cardPath(old,path,".luna-old"))return "The card path is too long.";
  error=snapshotCard(path,backup,progress);if(error)return error;
  error=copyCardBytes(source,stage,progress,NULL);if(!error)error=lunaVmcInspect(stage,platform,NULL);if(error)return error;
  return publishReplacement(path,stage,old,platform);
}
static const char *formatCard(const char *stage,int platform,LunaVmcProgress progress);
const char *lunaVmcRecover(const char *path,const char *suffix,int platform,LunaVmcProgress progress) {
  unsigned count=platform==LUNA_VMC_PS1?9:4,choice=count;
  for(unsigned i=0;i<count;++i)if(!strcmp(suffix,lunaVmcRecoverySuffixes[i]))choice=i;
  int blank=!strcmp(suffix,".blank");
  if(choice==count && !blank)return "Choose a recovery candidate.";
  char source[LUNA_VMC_PATH],candidate[LUNA_VMC_PATH],backup[LUNA_VMC_PATH],stage[LUNA_VMC_PATH];
  if(!cardPath(source,path,suffix) || !cardPath(stage,path,".luna-recover"))return "The card path is too long.";
  const char *error=NULL;
  if(blank) {
    if(!pathFree(path))return "An existing card cannot be replaced with a blank recovery card.";
    for(unsigned i=1;i<count;++i) {
      if(!cardPath(candidate,path,lunaVmcRecoverySuffixes[i]))return "The card path is too long.";
      if(!pathFree(candidate) && !lunaVmcInspect(candidate,platform,NULL))return "A valid saved card exists. Choose that recovery candidate.";
    }
  } else {error=lunaVmcInspect(source,platform,NULL);if(error)return error;}
  for(unsigned i=0;i<count;++i) {
    if(!cardPath(candidate,path,lunaVmcRecoverySuffixes[i]))return "The card path is too long.";
    if(pathFree(candidate))continue;
    error=snapshotCard(candidate,backup,progress);if(error)return error;
  }
  if(choice!=3 || blank) {
    if(!pathFree(stage) && fileXioRemove(stage)<0)return "Cannot clear the backed-up recovery stage.";
    error=blank?formatCard(stage,platform,progress):copyCardBytes(source,stage,progress,NULL);if(error)return error;
  }
  error=lunaVmcInspect(stage,platform,NULL);if(error)return error;
  if(!pathFree(path) && fileXioRemove(path)<0)return "Cannot replace the backed-up current card.";
  if(fileXioRename(stage,path)<0)return "Recovery was interrupted. The verified candidate remains available.";
  error=lunaVmcInspect(path,platform,NULL);if(error)return error;
  for(unsigned i=1;i<count;++i) {
    cardPath(candidate,path,lunaVmcRecoverySuffixes[i]);
    if(!pathFree(candidate) && fileXioRemove(candidate)<0)return "Recovery cleanup was interrupted.";
  }
  return lunaVmcReady(path,platform);
}
static void createProgress(int percent,void *context) { LunaVmcProgress *fn=context;if(*fn)(*fn)(percent); }
static const char *formatCard(const char *stage,int platform,LunaVmcProgress progress) {
  if(platform==LUNA_VMC_PS2) {
    if(lunaCreateVMC8(stage,createProgress,&progress))return "Could not create the 8 MB card.";
  } else if(platform==LUNA_VMC_PS1) {
    // Keep the aligned 4 KiB transfer off the save worker's stack.
    enum { framesPerWrite=32, frameBytes=128, batchBytes=framesPerWrite*frameBytes };
    unsigned char (*frames)[frameBytes]=memalign(64,batchBytes);
    if(!frames)return "Not enough memory to create the card.";
    int fd=fileXioOpen(stage,FIO_O_WRONLY|FIO_O_CREAT|FIO_O_EXCL,0666);
    if(fd<0){free(frames);return "Cannot create the card.";}
    int bad=0;
    for(unsigned base=0;base<1024 && !bad;base+=framesPerWrite) {
      memset(frames,0,batchBytes);
      // Only the first 64 frames contain metadata. Empty frames have zero XOR.
      for(unsigned slot=0;slot<framesPerWrite && base+slot<64;++slot) {
        unsigned i=base+slot;
        unsigned char *frame=frames[slot];
        if(!i || i==63){frame[0]='M';frame[1]='C';}
        else if(i<=15){frame[0]=0xa0;frame[8]=frame[9]=0xff;}
        else if(i<=35){memset(frame,0xff,4);frame[8]=frame[9]=0xff;}
        for(unsigned j=0;j<127;++j)frame[127]^=frame[j];
      }
      bad=ioAll(fd,frames,batchBytes,1);
      if(progress && !(base%64))progress(base*100/1024);
    }
    free(frames);
    if(fileXioClose(fd)<0)bad=1;
    if(bad)return "Card creation was interrupted. Recover its staged copy.";
  } else return "Unknown memory card format.";
  return lunaVmcInspect(stage,platform,NULL);
}
const char *lunaVmcCreate(const char *path,int platform,LunaVmcProgress progress) {
  char stage[LUNA_VMC_PATH];
  if(!pathFree(path))return "A card already exists or cannot be checked.";
  const char *error=checkCardFiles(path,platform,1);if(error)return error;
  if(!cardPath(stage,path,".luna-new"))return "The card path is too long.";
  error=formatCard(stage,platform,progress);if(error)return error;
  if(!pathFree(path) || fileXioRename(stage,path)<0)return "Cannot publish the new card. Recover its staged copy.";
  if(progress)progress(100);
  return NULL;
}

const char *lunaVmcEnsure(const char *path,int platform,LunaVmcProgress progress) {
  return pathFree(path) ? lunaVmcCreate(path,platform,progress) : lunaVmcReady(path,platform);
}
