// Use MCMAN's filesystem for physical cards. Never write raw pages.
#include "save_manager.h"
#include "save_policy.h"
#include <libmc.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>

enum { ROOT_LIMIT = 512, FILE_LIMIT = 128, PS1_BLOCK = 8192, MAX_BYTES = 64 * 1024 * 1024 };
typedef struct {
  // GetDir has one shared cursor. Finish the root before entering a folder.
  sceMcTblGetDir roots[ROOT_LIMIT + 1], children[FILE_LIMIT + 3];
  unsigned char header[256];
  SaveSource source;
} CardScan;

typedef struct {
  SaveCard card;
  SaveEntry entry;
  int fd;
  unsigned index, offset;
} CardRead;

static const char changed[] = "Card changed or removed. Reopen the memory card.";
static const char readError[] = "Could not read the memory card.";
static const char noMemory[] = "Not enough memory to read saves.";

static int finish(int request) {
  int result;
  // A positive request value means a different command was already active.
  return request == 0 && mcSync(MC_WAIT, NULL, &result) == 1 ? result : -100;
}

static const char *probe(const SaveCard *card, unsigned *freeKB) {
  int type = 0, space = -1, formatted = 0;
  int status = finish(mcGetInfo(card->port, 0, &type, freeKB ? &space : NULL, &formatted));
  if (status == -2) return card->platform == LUNA_VMC_PS1 ?
      "Cannot read the PS1 card. Reinsert it when idle." : "This memory card is not formatted.";
  if (status != 0 && !(freeKB && status == -1)) return freeKB ? readError : changed;
  if (type != (card->platform == LUNA_VMC_PS1 ? MC_TYPE_PSX : MC_TYPE_PS2))
    return "Insert a memory card for the selected console.";
  if (!formatted || (freeKB && space < 0)) return readError;
  if (freeKB) *freeKB = (unsigned)space * (type == MC_TYPE_PSX ? 8 : 1);
  return NULL;
}

static int unpack(SaveFile *file, const sceMcTblGetDir *row) {
  memset(file, 0, sizeof(*file));
  // A 32-byte name need not have a terminator in the DMA table.
  for (int i = 0; i < 32 && row->EntryName[i]; ++i) {
    unsigned char c = row->EntryName[i];
    if (c < 32 || c == 127 || strchr("/\\:*?", c)) return 0;
    file->name[i] = c;
  }
  if (!file->name[0] || !strcmp(file->name, ".") || !strcmp(file->name, "..")) return 0;
  file->bytes = row->FileSizeByte;
  file->mode = row->AttrFile;
  file->attr = row->Reserve2;
  memcpy(file->created, &row->_Create, 8);
  memcpy(file->modified, &row->_Modify, 8);
  return 1;
}

/* The backup must be accepted by the same physical writer used by Copy.
 * MCMAN reports ordinary PS1 files with PSX set (typically 0x9417). */
static int deleteSupported(const SaveFile *file, int ps1) {
  // McSetDirEntryState refuses any name beginning with two dots.
  if (!ps1 && !strncmp(file->name, "..", 2)) return 0;
  return !file->attr && saveDeleteAllowed(file->mode) &&
         !(file->mode & ~(ps1 ? 0x9497u : 0x84b7u)) &&
         saveDeleteName(file->name) && strlen(file->name) <= (ps1 ? 20u : 31u);
}

/* Share save recognition with the incremental slot preview. */
static int prepareEntry(int ps1, const SaveFile *folder, SaveEntry *entry) {
  unsigned kind = folder->mode & MC_ATTR_OBJECT;
  if (kind != (ps1 ? MC_ATTR_FILE : MC_ATTR_SUBDIR) || !(folder->mode & MC_ATTR_READABLE)) return 0;
  memset(entry, 0, sizeof(*entry));
  strcpy(entry->name, folder->name);
  // Do not interpret an abandoned delete stage as a playable save, even
  // if icon.sys survived. Never traverse, resume or clean up this folder.
  if (!ps1 && !strncmp(folder->name, "LUNA-", 5) &&
      strspn(folder->name + 5, "0123456789ABCDEF") == 8 &&
      !strcmp(folder->name + 13, "-DEL")) {
    entry->interruptedDelete = 1;
    return 1;
  }
  if (!ps1) memcpy(entry->created, folder->created, sizeof(entry->created));
  entry->copyable = saveAllowed(folder->mode);
  entry->deletable = saveGameFolder(folder->name) && deleteSupported(folder, ps1);
  if (ps1) {
    if (strlen(folder->name) > 20 || !folder->bytes || folder->bytes > 15 * PS1_BLOCK ||
        folder->bytes % PS1_BLOCK || (folder->mode & MC_ATTR_PDAEXEC)) return 0;
  }
  return 1;
}

static int inspectChildren(CardScan *scan, SaveEntry *entry, int rows, int countOnly) {
  SaveSource *source = &scan->source;
  SaveFile *folder = &source->folder;
  if (rows < 0 || rows > FILE_LIMIT + 3) return -1;
  source->count = 0;
  int icon = 0;
  if (!saveGameFolder(folder->name) || (folder->mode & MC_ATTR_PSX) ||
      rows == FILE_LIMIT + 3) entry->copyable = 0;
  for (int i = 0; i < rows; ++i) {
    SaveFile file;
    if (!unpack(&file, &scan->children[i])) {
      const char *name = (const char *)scan->children[i].EntryName;
      if (strncmp(name, ".", 2) && strncmp(name, "..", 3)) entry->copyable = 0;
      continue;
    }
    if ((file.mode & MC_ATTR_OBJECT) != MC_ATTR_FILE || source->count == FILE_LIMIT ||
        file.bytes > MAX_BYTES - entry->bytes) {
      entry->copyable = 0;
      continue;
    }
    if (!strcmp(file.name, "icon.sys") && file.bytes >= sizeof(scan->header) &&
        (file.mode & MC_ATTR_READABLE)) icon = 1;
    // A preview needs the same bounds and icon test, but no copy inventory
    // or pairwise duplicate-name checks on large folders.
    if (countOnly) {
      if (icon) return 1;
      source->count++;
      entry->bytes += file.bytes;
      continue;
    }
    if (!saveAllowed(file.mode) || (file.mode & MC_ATTR_PSX)) entry->copyable = 0;
    if (!file.bytes || !deleteSupported(&file, 0) ||
        (!strcmp(file.name, "icon.sys") && file.bytes < 452)) entry->deletable = 0;
    for (unsigned j = 0; j < source->count; ++j)
      if (!strcasecmp(source->files[j].name, file.name)) {
        entry->deletable = 0;
        if (!strcmp(source->files[j].name, file.name)) entry->copyable = 0;
      }
    memcpy(&source->files[source->count++], &file, sizeof(file));
    entry->bytes += file.bytes;
  }
  return icon;
}

static int validHeader(int ps1, const unsigned char *header) {
  return ps1 ? !memcmp(header, "SC", 2) : savePs2Header(header);
}

// 1 is a recognized save, 0 unrelated data, -1 an incomplete scan.
static int inspect(const SaveCard *card, CardScan *scan, SaveEntry *entry) {
  SaveSource *source = &scan->source;
  SaveFile *folder = &source->folder;
  const int ps1 = card->platform == LUNA_VMC_PS1;
  if (!prepareEntry(ps1, folder, entry)) return 0;
  if (entry->interruptedDelete) return 1;
  char path[68];
  if (ps1) {
    memcpy(&source->files[0], folder, sizeof(*folder));
    source->count = 1;
    entry->bytes = folder->bytes;
    snprintf(path, sizeof(path), "/%s", folder->name);
  } else {
    snprintf(path, sizeof(path), "/%s/*", folder->name);
    int rows = finish(mcGetDir(card->port, 0, path, 0, FILE_LIMIT + 3, scan->children));
    int icon = inspectChildren(scan, entry, rows, 0);
    if (icon <= 0) return icon;
    snprintf(path, sizeof(path), "/%s/icon.sys", folder->name);
  }

  // mcOpen accepts MC mode bits. POSIX O_RDONLY can be zero.
  int fd = finish(mcOpen(card->port, 0, path, MC_ATTR_READABLE));
  if (fd < 0) return -1;
  int got = finish(mcRead(fd, scan->header, sizeof(scan->header)));
  if (finish(mcClose(fd)) || got != sizeof(scan->header)) return -1;
  if (!validHeader(ps1, scan->header)) return 0;
  if (ps1 && scan->header[3] != folder->bytes / PS1_BLOCK) entry->copyable = 0;
  saveTitle(entry->title, scan->header + (ps1 ? 4 : 192));
  entry->deletable &= entry->copyable;
  entry->files = source->count;
  unsigned hash = saveFingerprint(2166136261u, folder, sizeof(*folder));
  hash = saveFingerprint(hash, source->files, source->count * sizeof(SaveFile));
  entry->signature = saveFingerprint(hash, scan->header, sizeof(scan->header));
  return 1;
}

/* Slot preview owns one aligned set of RPC buffers, never a full SaveList.
 * Stop between folders for hotplug checks. Never yield an open descriptor
 * to another libmc user, even when the selection changes during mcOpen. */
struct SavePhysicalCount {
  CardScan scan;
  SaveEntry entry;
  int port, ps1, rows, next, count, fd, failed;
  enum { COUNT_ROOT, COUNT_NEXT, COUNT_CHILDREN, COUNT_OPEN, COUNT_READ, COUNT_CLOSE } stage;
};

SavePhysicalCount *savePhysicalCountStart(int port, int platform) {
  SavePhysicalCount *c = memalign(64, sizeof(*c));
  if (!c) return NULL;
  c->port = port;
  c->ps1 = platform == LUNA_VMC_PS1;
  c->next = c->count = c->failed = 0;
  c->stage = COUNT_ROOT;
  if (mcGetDir(port, 0, "/*", 0, ROOT_LIMIT + 1, c->scan.roots)) {
    free(c);
    return NULL;
  }
  return c;
}

int savePhysicalCountStep(SavePhysicalCount **scan, int pause, int cancel) {
  SavePhysicalCount *c = *scan;
  SaveFile *folder = &c->scan.source.folder;
  int result = -1, total = SAVE_COUNT_ERROR;
  char path[68];
  if (cancel) c->failed = SAVE_COUNT_CANCELLED;
  if (c->stage != COUNT_NEXT) {
    int done = mcSync(MC_NOWAIT, NULL, &result);
    if (!done) return SAVE_COUNT_PENDING;
    if (done < 0) result = -1;
  }
  switch (c->stage) {
    case COUNT_ROOT:
      if (result < 0 || result > ROOT_LIMIT) goto finish;
      c->rows = result;
      break;
    case COUNT_CHILDREN:
      if (c->failed || result < 0 || result > FILE_LIMIT + 3) goto finish;
      if (inspectChildren(&c->scan, &c->entry, result, 1)) {
        snprintf(path, sizeof(path), "/%s/icon.sys", folder->name);
        c->stage = COUNT_OPEN;
        if (mcOpen(c->port, 0, path, MC_ATTR_READABLE)) goto finish;
        return SAVE_COUNT_PENDING;
      }
      break;
    case COUNT_OPEN:
      if (result < 0) goto finish;
      c->fd = result;
      if (!c->failed && !mcRead(c->fd, c->scan.header, sizeof(c->scan.header))) {
        c->stage = COUNT_READ;
        return SAVE_COUNT_PENDING;
      }
      if (!c->failed) c->failed = SAVE_COUNT_ERROR;
      /* fall through */
    case COUNT_READ:
      if (!c->failed && result != sizeof(c->scan.header)) c->failed = SAVE_COUNT_ERROR;
      c->stage = COUNT_CLOSE;
      if (mcClose(c->fd)) goto finish;
      return SAVE_COUNT_PENDING;
    case COUNT_CLOSE:
      if (result || c->failed) goto finish;
      if (validHeader(c->ps1, c->scan.header)) ++c->count;
      break;
    case COUNT_NEXT:
      break;
  }
  if (c->failed) goto finish;
  c->stage = COUNT_NEXT;
  // Bound CPU work even for cards full of unrelated directories or files.
  int budget = 8;
  while (c->next < c->rows) {
    if (pause) return SAVE_COUNT_PAUSED;
    if (!budget--) return SAVE_COUNT_PENDING;
    if (!unpack(folder, &c->scan.roots[c->next++]) ||
        !prepareEntry(c->ps1, folder, &c->entry)) continue;
    if (c->entry.interruptedDelete) {
      ++c->count;
      continue;
    }
    if (c->ps1) {
      snprintf(path, sizeof(path), "/%s", folder->name);
      c->stage = COUNT_OPEN;
      if (mcOpen(c->port, 0, path, MC_ATTR_READABLE)) goto finish;
    } else {
      snprintf(path, sizeof(path), "/%s/*", folder->name);
      c->stage = COUNT_CHILDREN;
      if (mcGetDir(c->port, 0, path, 0, FILE_LIMIT + 3, c->scan.children)) goto finish;
    }
    return SAVE_COUNT_PENDING;
  }
  if ((unsigned)c->count <= sizeof(((SaveList *)0)->entries) / sizeof(SaveEntry))
    total = c->count;
finish:
  if (c->failed) total = c->failed;
  free(c);
  *scan = NULL;
  return total;
}

/* mcGetDir can omit hidden children and extended attributes. Require an
 * independent IOMAN inventory before copying a PS2 save. During deletion
 * only files from 'first' onward should remain in the staged directory. */
static const char *checkPs2Inventory(const SaveCard *card, const SaveSource *source,
                                     const char *name, unsigned first) {
  static const char unsupported[] = "Cannot safely copy hidden files or unsupported attributes.";
  char path[48];
  snprintf(path, sizeof(path), "mc%d:/%s", card->port, name);
  iox_stat_t stat;
  if (fileXioGetStat(path, &stat) < 0) return readError;
  if (stat.attr || source->folder.attr) return unsupported;
  int fd = fileXioDopen(path);
  if (fd < 0) return readError;
  unsigned count = 0;
  unsigned char seen[FILE_LIMIT] = {0};
  const char *error = NULL;
  for (;;) {
    iox_dirent_t row;
    int status = fileXioDread(fd, &row);
    if (status <= 0) { if (status < 0) error = readError; break; }
    if (!strncmp(row.name, ".", 2) || !strncmp(row.name, "..", 3)) continue;
    unsigned i = first;
    while (i < source->count && strncmp(row.name, source->files[i].name, 32)) ++i;
    if (i == source->count || seen[i] || row.stat.attr || source->files[i].attr ||
        row.stat.size != source->files[i].bytes) { error = unsupported; break; }
    seen[i] = 1;
    ++count;
  }
  if (fileXioDclose(fd) < 0 && !error) error = readError;
  if (!error && count + first != source->count) error = changed;
  return error;
}

// Re-resolve the exact directory and header at confirmation and again before
// publishing, without accepting a fresh card insertion during either check.
static const char *scanCard(const SaveCard *card, SaveList *list, const SaveEntry *expected,
                            SaveSource *out, int preview) {
  if (!card || card->port < 0 || card->port > 1 ||
      (card->platform != LUNA_VMC_PS1 && card->platform != LUNA_VMC_PS2)) return readError;
  mcInit(MC_TYPE_MC); // Also returns -1 if already bound.
  const char *error = probe(card, list ? &list->freeKB : NULL);
  if (error) return error;
  CardScan *scan = memalign(64, sizeof(*scan));
  if (!scan) return noMemory;
  int rows = finish(mcGetDir(card->port, 0, "/*", 0, ROOT_LIMIT + 1, scan->roots));
  if (rows < 0) error = readError;
  if (rows > ROOT_LIMIT) error = "Too many memory card entries.";
  int matched = 0;
  for (int i = 0; !error && i < rows; ++i) {
    if (!unpack(&scan->source.folder, &scan->roots[i])) continue;
    if (expected && strcmp(scan->source.folder.name, expected->name)) continue;
    SaveEntry entry;
    int result = inspect(card, scan, &entry);
    if (result < 0) { error = readError; break; }
    if (!result) continue;
    if (expected) {
      if (matched || (!preview && !entry.copyable) || entry.signature != expected->signature ||
          entry.files != expected->files || entry.bytes != expected->bytes) {
        error = changed;
        break;
      }
      if (!preview && card->platform == LUNA_VMC_PS2) {
        error = checkPs2Inventory(card, &scan->source, entry.name, 0);
        if (error) break;
      }
      matched = 1;
      if (out) {
        out->folder = scan->source.folder;
        out->count = scan->source.count;
        memcpy(out->files, scan->source.files, out->count * sizeof(SaveFile));
      }
    } else {
      if (list->count == sizeof(list->entries) / sizeof(*list->entries)) {
        error = "Too many saves on this memory card.";
        break;
      }
      list->entries[list->count++] = entry;
    }
  }
  free(scan);
  if (expected && !matched && !error) return changed;
  return error ? error : probe(card, NULL);
}

const char *savePhysicalList(const SaveCard *card, SaveList *list) {
  if (!list) return readError;
  memset(list, 0, sizeof(*list));
  const char *error = scanCard(card, list, NULL, NULL, 0);
  if (error) list->count = 0;
  return error;
}

const char *savePhysicalOpen(const SaveCard *card, const SaveEntry *entry, SaveSource *source) {
  if (!source || !entry || !entry->copyable) return "This save cannot be copied.";
  memset(source, 0, sizeof(*source));
  const char *error = scanCard(card, NULL, entry, source, 0);
  if (error) return error;
  CardRead *ctx = calloc(1, sizeof(*ctx));
  if (!ctx) return noMemory;
  ctx->card = *card;
  ctx->entry = *entry;
  ctx->fd = -1;
  source->context = ctx;
  return NULL;
}

static int closeFile(CardRead *ctx) {
  int fd = ctx->fd;
  ctx->fd = -1;
  return fd < 0 ? 0 : finish(mcClose(fd));
}

const char *savePhysicalRead(SaveSource *source, unsigned index, unsigned offset, void *data, unsigned bytes) {
  CardRead *ctx = source ? source->context : NULL;
  if (!ctx || !data || index >= source->count) return readError;
  const SaveFile *file = &source->files[index];
  if (offset > file->bytes || bytes > file->bytes - offset) return readError;
  if (!bytes) return NULL;
  if (ctx->fd < 0 || index != ctx->index) {
    if (closeFile(ctx)) return readError;
    char path[68];
    if (ctx->card.platform == LUNA_VMC_PS1) snprintf(path, sizeof(path), "/%s", file->name);
    else snprintf(path, sizeof(path), "/%s/%s", source->folder.name, file->name);
    ctx->fd = finish(mcOpen(ctx->card.port, 0, path, MC_ATTR_READABLE));
    if (ctx->fd < 0) return readError;
    ctx->index = index;
    ctx->offset = 0;
  }
  if (offset != ctx->offset && finish(mcSeek(ctx->fd, offset, SEEK_SET)) != (int)offset) return readError;
  if (finish(mcRead(ctx->fd, data, bytes)) != (int)bytes) return readError;
  ctx->offset = offset + bytes;
  if (ctx->offset == file->bytes && closeFile(ctx)) return readError;
  return NULL;
}

const char *savePhysicalClose(SaveSource *source) {
  CardRead *ctx = source ? source->context : NULL;
  if (!ctx) return readError;
  const char *error = closeFile(ctx) ? readError : scanCard(&ctx->card, NULL, &ctx->entry, NULL, 0);
  free(ctx);
  source->context = NULL;
  return error;
}

int savePhysicalIcon(const SaveCard *card, const SaveEntry *entry, int copy,
                     unsigned char *data, unsigned capacity) {
  if (!card || !entry || entry->interruptedDelete || !data || !capacity) return 0;
  SaveSource *source = calloc(1, sizeof(*source));
  if (!source) return 0;
  int bytes = 0;
  if (!scanCard(card, NULL, entry, source, 1)) {
    CardRead ctx = {.card=*card, .fd=-1};
    source->context = &ctx;
    bytes = saveIconData(source, card->platform, copy, data, capacity, savePhysicalRead);
    if (closeFile(&ctx) || probe(card, NULL)) bytes = 0;
  }
  free(source);
  return bytes;
}

#include "save_write.inc"
#include "save_delete_physical.inc"
