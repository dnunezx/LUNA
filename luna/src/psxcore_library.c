// Original LUNA PS1 library metadata reader, 2026.
#include "luna_psxcore_library.h"
#include "psxcore_cue.h"
#include "psxcore_file.h"
#include "psxcore_vcd.h"
#include "psxcore_hash.h"
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint32_t le32(const unsigned char *p) {
  return p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static uint32_t be32(const unsigned char *p) {
  return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
}
static int sector(FILE *file, uint64_t bytes, uint32_t lba, unsigned char out[2048], int *ioError) {
  unsigned char raw[NP_VCD_SECTOR_BYTES];
  uint64_t offset = NP_VCD_DATA_OFFSET + (uint64_t)lba * sizeof(raw);
  static const unsigned char sync[12] = {0,255,255,255,255,255,255,255,255,255,255,0};
  if (offset > bytes || sizeof(raw) > bytes-offset || offset > LONG_MAX) return -1;
  if (fseek(file, (long)offset, SEEK_SET) || fread(raw, 1, sizeof(raw), file) != sizeof(raw)) {
    *ioError=1;
    return -1;
  }
  if (memcmp(raw, sync, sizeof(sync))) return -1;
  unsigned start = raw[15] == 1 ? 16 : raw[15] == 2 ? 24 : 0;
  if (!start || (start == 24 && ((raw[18]&0x20) || memcmp(raw+16,raw+20,4)))) return -1;
  memcpy(out,raw+start,2048);
  return 0;
}
static int serialValid(const char *s) {
  for (unsigned i=0;i<11;++i) {
    if (i==4) { if (s[i]!='_' && s[i]!='-') return 0; }
    else if (i==8) { if (s[i]!='.') return 0; }
    else if (i<4) { if (s[i]<'A'||s[i]>'Z') return 0; }
    else if (s[i]<'0'||s[i]>'9') return 0;
  }
  return 1;
}
static void bootSerial(const char *text, size_t bytes, char id[12]) {
  for (size_t p=0;p+4<bytes;++p) {
    if (p && text[p-1]!='\n' && text[p-1]!='\r') continue;
    while (p<bytes && (text[p]==' '||text[p]=='\t')) ++p;
    if (p+4>=bytes || memcmp(text+p,"BOOT",4)) continue;
    p+=4;
    while (p<bytes && (text[p]==' '||text[p]=='\t')) ++p;
    if (p==bytes || text[p++]!='=') continue;
    size_t end=p;
    while (end<bytes && text[end]!='\n' && text[end]!='\r') ++end;
    for (;p+11<=end;++p) if (serialValid(text+p)) {
      // Match PSXCore's CUE and VCD serial normalization for artwork and region checks.
      memcpy(id,text+p,11); id[4]='_'; id[11]=0; return;
    }
  }
}
static void readSerial(FILE *file, uint64_t bytes, char id[12], int *ioError) {
  unsigned char data[2048];
  if (sector(file,bytes,16,data,ioError) || data[0]!=1 || memcmp(data+1,"CD001",5) || data[6]!=1) return;
  const unsigned char *r=data+156;
  if (r[0]<34 || !(r[25]&2) || le32(r+2)!=be32(r+6) || le32(r+10)!=be32(r+14)) return;
  uint32_t root=le32(r+2), length=le32(r+10);
  if (!length || length>65536) return;
  for (unsigned block=0;block<(length+2047)/2048;++block) {
    if (root>UINT32_MAX-block || sector(file,bytes,root+block,data,ioError)) return;
    unsigned limit=length-block*2048; if(limit>2048)limit=2048;
    for (unsigned p=0;p<limit;) {
      r=data+p; unsigned n=r[0]; if(!n)break;
      if(n<34 || n>limit-p || r[32]>n-33)return;
      if(r[32]==12 && !memcmp(r+33,"SYSTEM.CNF;1",12) && !(r[25]&2) &&
         le32(r+2)==be32(r+6) && le32(r+10)==be32(r+14)) {
        uint32_t extent=le32(r+2), count=le32(r+10);
        char text[4096]; if(!count || count>sizeof(text))return;
        for(unsigned i=0;i<(count+2047)/2048;++i) {
          if(extent>UINT32_MAX-i || sector(file,bytes,extent+i,data,ioError))return;
          unsigned take=count-i*2048; if(take>2048)take=2048;
          memcpy(text+i*2048,data,take);
        }
        bootSerial(text,count,id); return;
      }
      p+=n;
    }
  }
}

static void artworkID(NpSha256 *hash, char id[12]) {
  unsigned char digest[32];
  np_sha256_final(hash,digest);
  snprintf(id,12,"PSX%02X%02X%02X%02X",digest[0],digest[1],digest[2],digest[3]);
}

// The CUE parser can return the same error for malformed text and a failed
// read. Preserve the actual I/O failure so an incomplete scan retains the
// last known entry, while malformed images can still be removed.
static int cueOpen(void *context, const char *path, uint32_t *bytes) {
  const char **error=context;
  struct stat info;
  if(stat(path,&info)) { *error="disc-open"; return -1; }
  if(!S_ISREG(info.st_mode) || info.st_size<=0 || (uint64_t)info.st_size>INT32_MAX)
    return -1;
  *bytes=(uint32_t)info.st_size;
  int fd=open(path,O_RDONLY);
  if(fd<0)*error="disc-open";
  return fd;
}

static int cueClose(void *context, int fd) {
  int result=close(fd);
  if(result<0)*(const char **)context="disc-read";
  return result;
}

static int cueSeek(void *context, int fd, uint32_t offset) {
  (void)context;
  return lseek(fd,(off_t)offset,SEEK_SET)==(off_t)offset ? 0 : -1;
}

static int cueRead(void *context, int fd, void *out, unsigned bytes) {
  int n=read(fd,out,bytes);
  if(n<=0)*(const char **)context="disc-read";
  return n;
}

static int cueCheckEnd(void *context, int fd, uint32_t bytes) {
  // MMCEMAN can fail reads at EOF. Check the open handle for growth instead.
  if(lseek(fd,0,SEEK_END)==(off_t)bytes)return 0;
  *(const char **)context="disc-read";
  return -1;
}

// Serial lookup normally treats unreadable sectors like missing SYSTEM.CNF.
// A failed seek, changed BIN size or short read must not create a new ID.
static int cueSerialAt(void *context, uint32_t offset, void *out, unsigned bytes) {
  NpCue *cue=context;
  if(np_cue_read(cue,offset,out,bytes)==(int)bytes)return 0;
  *(const char **)cue->context="disc-read";
  return -1;
}

const char *lunaPsxCueOpen(NpCue *cue, const char *path, const char **ioError) {
  static const NpCueIo io={cueOpen,cueClose,cueSeek,cueRead};
  *ioError=NULL;
  const char *error=np_cue_open_with_size_check(cue,path,&io,ioError,cueCheckEnd);
  return *ioError ? *ioError : error;
}

static const char *cueDiscInfo(const char *path, char id[12]) {
  const char *device=strchr(path,':');
  if(!np_file_image_path_valid(device ? device+1 : path,NP_FILE_PATH_BYTES))
    return "file-image-path";
  NpCue *cue=malloc(sizeof(*cue));
  if(!cue)return "disc-memory";

  const char *ioError=NULL;
  const char *error=lunaPsxCueOpen(cue,path,&ioError);
  if(!error) {
    char serial[16];
    int dashed;
    np_disc_serial(cueSerialAt,cue,cue->image_bytes,serial,&dashed);
    if(ioError)error=ioError;
    else if(serial[0]) memcpy(id,serial,12);
    else {
      // Use the same artwork fingerprint as the VCD reader, on the virtual image.
      NpSha256 hash;
      unsigned char data[4096];
      np_sha256_init(&hash);
      np_sha256_update(&hash,cue->header,sizeof(cue->header));
      uint32_t end=NP_VCD_DATA_OFFSET+16*sizeof(data);
      if(end>cue->image_bytes)end=cue->image_bytes;
      for(uint32_t offset=NP_VCD_DATA_OFFSET;offset<end;) {
        unsigned bytes=end-offset;
        if(bytes>sizeof(data))bytes=sizeof(data);
        if(np_cue_read(cue,offset,data,bytes)!=(int)bytes) { error="disc-read"; break; }
        np_sha256_update(&hash,data,bytes);
        offset+=bytes;
      }
      if(!error)artworkID(&hash,id);
    }
  }
  np_cue_close(cue);
  if(ioError)error=ioError;
  free(cue);
  if(error)id[0]=0;
  return error;
}

const char *lunaPsxDiscInfo(const char *path, char titleID[12]) {
  if(!path || !titleID)return "disc-input";
  titleID[0]=0;
  if(np_cue_filename(path))return cueDiscInfo(path,titleID);
  FILE *file=fopen(path,"rb"); if(!file)return "disc-open";
  const char *error=NULL;
  unsigned char header[NP_VCD_HEADER_BYTES];
  if(fseek(file,0,SEEK_END))error="disc-read";
  long bytes=error?-1:ftell(file);
  if(bytes<0)error="disc-read";
  else if((uint64_t)bytes>INT32_MAX)error="disc-size";
  else if((unsigned long)bytes<sizeof(header))error="short-header";
  if(!error && (fseek(file,0,SEEK_SET) || fread(header,1,sizeof(header),file)!=sizeof(header)))error="disc-read";
  if(!error)error=np_vcd_check(header,sizeof(header),(uint64_t)bytes,NULL);
  if(!error) {
    int ioError=0;
    readSerial(file,(uint64_t)bytes,titleID,&ioError);
    if(ioError)error="disc-read";
    else if(!titleID[0]) {
      // Artwork identity only; card selection is independent of disc hashes.
      NpSha256 hash; unsigned char data[4096];
      np_sha256_init(&hash); np_sha256_update(&hash,header,sizeof(header));
      if(fseek(file,NP_VCD_DATA_OFFSET,SEEK_SET))error="disc-read";
      uint32_t remaining=(uint32_t)bytes-NP_VCD_DATA_OFFSET;
      for(unsigned i=0;!error && i<16 && remaining;++i) {
        size_t n=remaining<sizeof(data)?remaining:sizeof(data);
        if(fread(data,1,n,file)!=n) { error="disc-read"; break; }
        np_sha256_update(&hash,data,n);
        remaining-=n;
      }
      if(!error)artworkID(&hash,titleID);
    }
  }
  int readError=ferror(file), closed=fclose(file);
  if(readError || closed)error="disc-read";
  if(error)titleID[0]=0;
  return error;
}
