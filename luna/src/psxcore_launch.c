// Original LUNA PSXCore handoff, 2026.
#include "luna_psxcore.h"
#include "psxcore_cue.h"
#include "psxcore_staged_args.h"
#include "devices/devices.h"
#include "ui/ambient.h"
#include "ui/art_cache.h"
#include "ui/handoff.h"
#include "ui/pad.h"
#include "ui/graphics.h"
#include <dmaKit.h>
#include <kernel.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
extern unsigned char luna_psx_stub_start[],luna_psx_stub_end[];
_Static_assert(offsetof(LunaPsxTransfer,argc)==136,"transfer argc offset");
_Static_assert(offsetof(LunaPsxTransfer,argv)==140,"transfer argv offset");
_Static_assert(LUNA_PSX_STAGE+LUNA_PSX_CAPACITY<=LUNA_PSX_CONTROL,"stage boundary");
_Static_assert(LUNA_PSX_CONTROL+sizeof(LunaPsxTransfer)<=LUNA_PSX_STUB,"plan boundary");
static int prepared;
_Static_assert(NP_STAGED_ARGS_ADDRESS>=LUNA_PSX_STUB+4096 &&
    NP_STAGED_ARGS_ADDRESS+sizeof(NpStagedArgs)<=LUNA_PSX_STACK-8192,"launch argument reservation");
_Static_assert(LUNA_PSX_MAX_ARGS<=NP_STAGED_ARGS_LIMIT &&
    LUNA_PSX_ARGUMENT_BYTES<=NP_STAGED_ARGS_BYTES,"launch argument limits");

static int bootstrapHasToken(const unsigned char *bytes,size_t size,const char *token) {
    size_t tokenBytes=strlen(token)+1;
    for(size_t offset=0;offset+tokenBytes<=size;++offset)
        if(!memcmp(bytes+offset,token,tokenBytes))return 1;
    return 0;
}

const char *lunaPsxPrepare(const char *bootstrap,unsigned argumentCount,
    const char *const arguments[]) {
    prepared=0;
    uintptr_t stack;asm volatile("move %0,$sp":"=r"(stack));
    // Unlike a linker static-data limit, EndOfHeap bounds all SDK allocations,
    // including audio/art thread stacks. The PSXCore build sets a finite heap.
    if((unsigned)GetMemorySize()<0x02000000u || (uintptr_t)EndOfHeap()>LUNA_PSX_STAGE ||
       stack>=LUNA_PSX_STAGE)return "frontend-memory-reservation";
    LunaPsxTransfer plan;
    const char *error=lunaPsxArgumentsCheck(bootstrap,argumentCount,arguments,&plan);
    if(error)return error;
    FILE *f=fopen(bootstrap,"rb");if(!f)return "bootstrap-open";
    long bytesOnDisk=fseek(f,0,SEEK_END)?-1:ftell(f);
    if(bytesOnDisk<=0 || (unsigned long)bytesOnDisk>LUNA_PSX_CAPACITY || fseek(f,0,SEEK_SET)) {
        fclose(f);return "bootstrap-read-size";
    }
    size_t n=fread((void *)LUNA_PSX_STAGE,1,(size_t)bytesOnDisk,f);
    int bad=n!=(size_t)bytesOnDisk || ferror(f) || fseek(f,0,SEEK_END) || ftell(f)!=bytesOnDisk;
    if(fclose(f) || bad)return "bootstrap-read-size";
    // Reject features unavailable in an older bootstrap before leaving the library.
    const unsigned char *bytes=(const unsigned char *)LUNA_PSX_STAGE;
    for(unsigned i=0;i+1<argumentCount;++i)
        if(!strcmp(arguments[i],"--file") && np_cue_filename(arguments[i+1]) &&
           !bootstrapHasToken(bytes,n,"cue-layout-unverified"))
            return "This PSXCore bootstrap does not support BIN/CUE. Update PSXCore.";
    for(unsigned i=0;i+1<argumentCount;++i)
        if(!strcmp(arguments[i],"--backend") && strcmp(arguments[i+1],"ata") &&
           strcmp(arguments[i+1],"usb") && !bootstrapHasToken(bytes,n,"--pfs-partition"))
            return "Update PSXCore to use additional PS1 game drives.";
    static const struct { const char *option, *error; } features[] = {
        {"--mmce-save-states", "Update PSXCore to use MMCE game files."},
        {"--code-validation", "This PSXCore bootstrap does not support Code Validation On. Update PSXCore."},
        {"--disc-set", "This PSXCore bootstrap does not support disc sets. Update PSXCore."},
        {"--cue-disc-set", "Update PSXCore to swap BIN/CUE discs directly."},
        {"--hdtv-fix", "This PSXCore bootstrap does not support HDTV Fix. Update PSXCore."},
        {"--physical-card0-write", "Update PSXCore to use writable PS1 memory cards."},
        {"--mmce-card0-write", "Update PSXCore to use writable PS1 memory cards."},
    };
    for(unsigned i=0;i<sizeof(features)/sizeof(features[0]);++i) {
        const char *option=features[i].option;
        unsigned arg=0;
        while(arg<argumentCount && strcmp(arguments[arg],option))++arg;
        if(arg==argumentCount)continue;
        if(!bootstrapHasToken(bytes,n,option))return features[i].error;
    }
    size_t used=strlen(bootstrap)+1;
    for(unsigned i=0;i<argumentCount;++i)used+=strlen(arguments[i])+1;
    if(np_staged_args_needed(plan.argc,used)) {
        if(!bootstrapHasToken(bytes,n,NP_STAGED_ARGS_OPTION))
            return "Update PSXCore to support extended launch arguments.";
        if(np_staged_args_pack((NpStagedArgs *)NP_STAGED_ARGS_ADDRESS,plan.argc,plan.strings,used))
            return "launch-arguments-size";
        const char *shortArgs[]={NP_STAGED_ARGS_OPTION};
        error=lunaPsxArgumentsCheck("PSX",1,shortArgs,&plan);
        if(error)return error;
    }
    error=lunaPsxBootstrapCheck((void *)LUNA_PSX_STAGE,n,&plan.elf);
    if(error)return error;
    size_t stubBytes=luna_psx_stub_end-luna_psx_stub_start;
    if(!stubBytes || stubBytes>4096)return "transfer-stub-size";
    memcpy((void *)LUNA_PSX_CONTROL,&plan,sizeof(plan));
    memcpy((void *)LUNA_PSX_STUB,luna_psx_stub_start,stubBytes);
    prepared=1;
    return NULL;
}
void lunaPsxExecute(void) {
    if(!prepared)__builtin_trap();
    uiPlayLaunchTransition();
    ambientStop();
    // Finish queued GPU DMA before freeing art pixels; then join all artwork
    // workers before closing frontend I/O and replacing code or thread stacks.
    gsKit_queue_exec(gsGlobal);gsKit_finish();dmaKit_wait_fast();
    artCacheShutdown();closePad();syncDeviceMap();
    FlushCache(0);FlushCache(2);TerminateLibrary();DIntr();
    ((void (*)(LunaPsxTransfer *))LUNA_PSX_STUB)((LunaPsxTransfer *)LUNA_PSX_CONTROL);
    __builtin_trap();
}
