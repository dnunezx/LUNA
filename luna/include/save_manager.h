#ifndef LUNA_SAVE_MANAGER_H
#define LUNA_SAVE_MANAGER_H

#include "vmc_storage.h"

/* Physical ports 0 and 1 accept new saves only from virtual cards (port -1). */
typedef struct {
  int platform, port;
  char path[256];
} SaveCard;

typedef struct {
  char name[33], title[96];
  unsigned bytes, files, signature;
  int copyable;
  unsigned char created[8]; /* PS2 directory date, zero when unavailable */
  int deletable;
  unsigned deletePayload; /* Nonzero only after checking the selected save. */
  int interruptedDelete; /* Read-only PS2 staging directory, possibly empty. */
} SaveEntry;

typedef struct {
  unsigned count, freeKB;
  SaveEntry entries[256];
} SaveList;

typedef struct {
  char name[33];
  unsigned bytes, mode, attr;
  unsigned char created[8], modified[8];
} SaveFile;

/* PS1 exposes one complete block stream. PS2 exposes a flat directory. */
typedef struct {
  SaveFile folder;
  unsigned count;
  SaveFile files[128];
  void *context;
} SaveSource;

/* Zero-initialize for a browser visit. Only VMC directory state is retained.
 * Close before copying, switching cards or leaving. Returns the SC header and
 * frames (512 bytes) or the PS2 model byte count, zero if unavailable. */
typedef struct { void *context; } SaveIconSession;
enum { SAVE_ICON_DELETE = 2 };
int saveVmcIcon(const SaveCard *card, const SaveEntry *entry, int copy,
                unsigned char *data, unsigned capacity, SaveIconSession *session);
int savePhysicalIcon(const SaveCard *card, const SaveEntry *entry, int copy,
                     unsigned char *data, unsigned capacity);
void saveIconClose(SaveIconSession *session);
static inline int saveReadIcon(const SaveCard *card, const SaveEntry *entry, int copy,
                               unsigned char *data, unsigned capacity, SaveIconSession *session) {
  if (!card || !entry || !data || !capacity) return 0;
  if (card->port == -1) return saveVmcIcon(card, entry, copy, data, capacity, session);
  saveIconClose(session);
  return savePhysicalIcon(card, entry, copy, data, capacity);
}

void saveTitle(char out[96], const unsigned char *sjis);
const char *savePhysicalList(const SaveCard *card, SaveList *list);
/* Read-only slot preview. Step once per frame until a count or error frees the
 * scan. Only PAUSED permits a slot probe. Keep stepping on cancel to close
 * any open file and retire the last RPC before handing libmc to another user. */
typedef struct SavePhysicalCount SavePhysicalCount;
enum { SAVE_COUNT_ERROR = -1, SAVE_COUNT_PENDING = -2, SAVE_COUNT_PAUSED = -3,
       SAVE_COUNT_CANCELLED = -4 };
SavePhysicalCount *savePhysicalCountStart(int port, int platform);
int savePhysicalCountStep(SavePhysicalCount **scan, int pause, int cancel);
const char *savePhysicalOpen(const SaveCard *card, const SaveEntry *entry, SaveSource *source);
const char *savePhysicalRead(SaveSource *source, unsigned index, unsigned offset, void *data, unsigned bytes);
const char *savePhysicalClose(SaveSource *source);
/* Snapshot of the card being confirmed, never permission to overwrite. */
typedef struct { unsigned signature, nonempty; } SaveTargetCheck;
const char *savePhysicalReady(const SaveCard *to, const SaveEntry *entry, SaveTargetCheck *check);
const char *savePhysicalUnchanged(const SaveCard *to, const SaveTargetCheck *check);
const char *savePhysicalCopy(const SaveCard *from, const SaveEntry *entry, const SaveCard *to,
                             LunaVmcProgress progress, const SaveTargetCheck *check);
const char *savePhysicalBackup(const SaveCard *physical, const SaveCard *blank,
                               LunaVmcProgress progress, const SaveTargetCheck *check);
/* Deletion always starts with a fresh confirmation snapshot. An independently
 * verified, restorable one-save VMC must exist before touching the card. */
int savePhysicalCanDelete(const SaveCard *card, const SaveEntry *entry);
const char *savePhysicalDeleteReady(const SaveCard *card, SaveEntry *entry, SaveTargetCheck *check);
const char *savePhysicalDeleteBackup(const SaveCard *physical, const SaveEntry *entry,
                                     const SaveCard *blank, LunaVmcProgress progress, SaveEntry *archived);
const char *savePhysicalDelete(const SaveCard *card, const SaveEntry *entry,
                               const SaveTargetCheck *check, const SaveCard *blank,
                               LunaVmcProgress progress, int *backedUp);
const char *saveVmcList(const SaveCard *card, SaveList *list);
const char *saveVmcOpen(const SaveCard *card, const SaveEntry *entry, SaveSource *source);
const char *saveVmcRead(SaveSource *source, unsigned index, unsigned offset, void *data, unsigned bytes);
const char *saveVmcClose(SaveSource *source);
/* Bind Copy to the image selected before the confirmation dialog. */
typedef struct {
  unsigned bytes, signature;
  unsigned char mtime[8];
} SaveVmcTarget;
const char *saveVmcReady(const SaveCard *to, SaveVmcTarget *target, LunaVmcProgress progress);
const char *saveVmcCopy(const SaveCard *from, const SaveEntry *entry, const SaveCard *to,
                        LunaVmcProgress progress, const SaveVmcTarget *target);
/* Check eligibility without I/O, then fingerprint a local entry before asking
 * for confirmation. Delete reports a verified Restore path even on later error. */
int saveVmcCanDelete(const SaveCard *card, const SaveEntry *entry);
const char *saveVmcDeleteReady(const SaveCard *card, SaveEntry *entry);
const char *saveVmcDelete(const SaveCard *card, const SaveEntry *entry,
                          char backup[LUNA_VMC_PATH], LunaVmcProgress progress);

#endif
