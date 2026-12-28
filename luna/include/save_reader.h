/* Nexus read-only raw PS2 card core. Copyright (c) 2026 Danny Nunez. MIT.
 * Format research: Ross Ridge's public-domain mymc; see docs/VMC-READER-V01.md.
 * Caller serializes every call, including cancel/close; callbacks may not reenter.
 */
#ifndef LUNA_SAVE_READER_H
#define LUNA_SAVE_READER_H
#include "save_manager.h"

typedef unsigned int nxv_u32;
typedef unsigned short nxv_u16;
typedef unsigned long long nxv_u64;
enum { NXV_OK=0, NXV_MORE=1, NXV_END=2, NXV_UNSUPPORTED=-1, NXV_CORRUPT=-2,
       NXV_IO=-3, NXV_LIMIT=-4, NXV_STALE=-5, NXV_CANCELED=-6,
       NXV_ARGUMENT=-7, NXV_NOT_READY=-8 };
#define NXV_WORKSPACE 344064u
#define NXV_IMAGE_BYTES 8388608u
#define NXV_IMAGE64_BYTES 67108864u
#define NXV_PS1_IMAGE_BYTES 131072u
#define NXV_PS1_BLOCK_BYTES 8192u
#define NXV_MAX_CLUSTERS (NXV_IMAGE64_BYTES / 1024u)
#define NXV_MAX_SAVES 256u

typedef struct {
    void *context;
    nxv_u64 bytes;
    /* Exact number of bytes read, or negative. No source writes in this API. */
    int (*read)(void *, nxv_u64, void *, nxv_u32);
    /* 1 unchanged, 0 changed, negative error. Must include image AND volume. */
    int (*unchanged)(void *);
    int (*canceled)(void *);
} nxv_source;
typedef struct { nxv_u64 session; nxv_u32 index; } nxv_save_ref;
typedef struct { nxv_u64 session; nxv_u32 serial, slot; } nxv_file_ref;
typedef struct {
    char name[33];
    nxv_u16 mode;
    nxv_u32 attributes, length;
    unsigned char created[8], modified[8];
    int directory;
} nxv_entry;
typedef struct {
    nxv_entry entry;
    nxv_save_ref reference;
    nxv_u32 file_count, logical_bytes, allocated_clusters;
} nxv_save;
typedef struct {
    nxv_u32 image_bytes, cluster_bytes, structural_free_clusters;
    nxv_u32 sdk_model_free_clusters, allocation_window_clusters, save_count;
} nxv_info;

/* The caller supplies the workspace for the lifetime of the card. */
typedef union { nxv_u64 alignment; unsigned char bytes[NXV_WORKSPACE]; } nxv_workspace;
typedef struct nxv_card nxv_card;
/* Tag must be nonzero and never reused for a different/reopened image session. */
int nxv_begin(nxv_workspace *, const nxv_source *, nxv_u64 session, nxv_card **);
/* 1..8 work units/call, at most 64 source cluster reads; no blocking sleeps.
 * MORE until ALL metadata/allocation validation completes. Ready results never
 * include a partial tree. Backend read latency remains the caller's contract. */
int nxv_step(nxv_card *, unsigned int units);
int nxv_get_info(nxv_card *, nxv_info *);
int nxv_get_save(nxv_card *, nxv_u32 index, nxv_save *);
/* One directory record per call. MORE skips dot/deleted entries. Returned file
 * reference owns one of four handles; close it. Directories return no handle.
 * Cursor is an entry index; no recursive path interpretation. */
int nxv_next_file(nxv_card *, nxv_save_ref, nxv_u32 *cursor, nxv_entry *, nxv_file_ref *);
int nxv_read_file(nxv_card *, nxv_file_ref, nxv_u32 offset, void *, nxv_u32 capacity, nxv_u32 *read_bytes);
int nxv_close_file(nxv_card *, nxv_file_ref);
/* Core is synchronous: after a call returns no callback is retained in flight.
 * External native workers still need independent session leases until joined. */
void nxv_cancel(nxv_card *);
void nxv_close(nxv_card *);

int nxv_ps1_read(nxv_card *card, nxv_save_ref ref, unsigned offset, void *data, unsigned bytes);

typedef int (*nxv_draft_write)(void *, nxv_u64, const void *, nxv_u32);
typedef const char *(*nxv_save_read)(SaveSource *, unsigned, unsigned, void *, unsigned);
/* The original image stays read-only. Each output byte is emitted at most once,
 * so a fresh pass can verify every changed range against the reopened draft. */
const char *nxv_import(nxv_card *, SaveSource *, nxv_save_read, nxv_draft_write, void *);
/* Emit only the selected save's deletion metadata. Like import, this consumes
 * the in-memory allocation map. Reopen the original for each verification pass. */
const char *nxv_delete(nxv_card *card, const char *name, nxv_draft_write write, void *context);
#endif
