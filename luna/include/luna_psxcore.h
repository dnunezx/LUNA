// Original LUNA PSXCore staged transfer, 2026.
#ifndef LUNA_PSXCORE_LAUNCH_H
#define LUNA_PSXCORE_LAUNCH_H
#include "psxcore_elf.h"
#include <stddef.h>
#include <stdint.h>
struct Target;
#define LUNA_PSX_STAGE 0x01000000u
#define LUNA_PSX_CAPACITY 0x00400000u
#define LUNA_PSX_CONTROL 0x01401000u
#define LUNA_PSX_STUB 0x01402000u
#define LUNA_PSX_STACK 0x01410000u
#define LUNA_PSX_MAX_ARGS 32u
#define LUNA_PSX_ARGUMENT_BYTES 3072u
typedef struct {
    NpElf elf;
    uint32_t argc, argv[LUNA_PSX_MAX_ARGS];
    char strings[LUNA_PSX_ARGUMENT_BYTES];
} LunaPsxTransfer;

// psxcore_transfer.S loads these fields by byte offset. Check the shared
// contract wherever the frontend builds a boot or launch plan.
_Static_assert(offsetof(LunaPsxTransfer,elf)==0 &&
               offsetof(NpElf,entry)==0 && offsetof(NpElf,count)==4 &&
               offsetof(NpElf,segments)==8, "transfer ELF layout");
_Static_assert(sizeof(NpSegment)==16 && offsetof(NpSegment,offset)==0 &&
               offsetof(NpSegment,address)==4 && offsetof(NpSegment,filesz)==8 &&
               offsetof(NpSegment,memsz)==12, "transfer segment layout");
_Static_assert(offsetof(LunaPsxTransfer,argc)==136 &&
               offsetof(LunaPsxTransfer,argv)==140, "transfer argument layout");
_Static_assert(LUNA_PSX_STAGE==0x01000000u && LUNA_PSX_STACK==0x01410000u,
               "transfer stub memory addresses");
_Static_assert(LUNA_PSX_STAGE+LUNA_PSX_CAPACITY<=LUNA_PSX_CONTROL,"stage boundary");
_Static_assert(LUNA_PSX_CONTROL+sizeof(LunaPsxTransfer)<=LUNA_PSX_STUB,"plan boundary");

static inline int lunaPsxBootstrapSizeValid(size_t bytes) {
    return bytes>=52 && bytes<=LUNA_PSX_CAPACITY;
}

const char *lunaPsxBootstrapCheck(const void *bytes,size_t size,NpElf *out);
// Construct the complete argv. Long launches are staged before ExecPS2.
// argumentCount excludes argv[0], which is the bootstrap path.
const char *lunaPsxArgumentsCheck(const char *bootstrap,unsigned argumentCount,
    const char *const arguments[],LunaPsxTransfer *out);
// Prepares everything while the library is usable; no worker shutdown on error.
const char *lunaPsxPrepare(const char *bootstrap,unsigned argumentCount,
    const char *const arguments[]);
void lunaPsxExecute(void) __attribute__((noreturn));
// 0: staged, 1: missing cards require explicit creation, -1: preparation error.
// startDisc is zero-based.
int lunaPsxPrepareTitleCards(struct Target *target, int createCards, int codeValidation,
    int hdtvFix, int startDisc, char *error, size_t size,
    int (*progress)(uint64_t completed, uint64_t total));
#endif
