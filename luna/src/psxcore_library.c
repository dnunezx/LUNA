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

// Use the runtime ISO reader for both formats. A failed read must preserve
// the previous catalog entry, while a missing serial can use an artwork ID.
typedef struct { FILE *file; int failed; } VcdReader;
static int vcdSerialAt(void *context, uint32_t offset, void *out, unsigned bytes) {
  VcdReader *reader=context;
  // lunaPsxDiscInfo limits file size to INT32_MAX before serial lookup.
  if(fseek(reader->file,(long)offset,SEEK_SET) || fread(out,1,bytes,reader->file)!=bytes) {
    reader->failed=1;
    return -1;
  }
  return 0;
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
    VcdReader reader={.file=file};
    char serial[16];
    int dashed;
    np_disc_serial(vcdSerialAt,&reader,(uint64_t)bytes,serial,&dashed);
    if(reader.failed)error="disc-read";
    else if(serial[0])memcpy(titleID,serial,12);
    else {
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
