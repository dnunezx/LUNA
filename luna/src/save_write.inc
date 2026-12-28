// A physical destination is never a raw VMC. Read and close the virtual
// source before creating anything, including a temporary PS2 directory.
typedef struct {
  const SaveCard *card;
  int port, rows, started;
  unsigned freeKB, offset[FILE_LIMIT], total, done;
  SaveSource *source;
  unsigned char *data;
  LunaVmcProgress progress;
  sceMcTblGetDir roots[ROOT_LIMIT + 1];
  unsigned char compare[4096] __attribute__((aligned(64)));
} SaveWrite;

static const char notSupported[] = "This save cannot be written to a physical card.";
static const char collision[] = "This name is already in use on the card. Nothing was replaced.";
static const char fullCard[] = "The destination card does not have enough free space.";

static SaveWrite *writeBegin(const SaveCard *card) {
  SaveWrite *w = memalign(64, sizeof(*w));
  if (!w) return NULL;
  memset(w, 0, sizeof(*w));
  w->card = card;
  w->port = card->port;
  return w;
}

static int writeTarget(const SaveCard *to) {
  return to && (unsigned)to->port < 2 &&
         (to->platform == LUNA_VMC_PS1 || to->platform == LUNA_VMC_PS2);
}

static int writeName(const char *name, unsigned limit) {
  if (!name[0] || !strcmp(name, ".") || !strcmp(name, "..")) return 0;
  for (unsigned i = 0; name[i]; i++) {
    unsigned char c = name[i];
    if (i >= limit || c < 32 || c == 127 || strchr("/\\:*?", c)) return 0;
  }
  return 1;
}

static const char *writeCheck(SaveWrite *w) {
  // Unlike slot discovery, a new insertion (-1) must abort the operation.
  return probe(w->card, NULL);
}

static const char *writeRootCheck(SaveWrite *w, const char *name, int mustExist, unsigned size) {
  int type = 0, space = -1, formatted = 0;
  int ps1 = w->card->platform == LUNA_VMC_PS1;
  if (finish(mcGetInfo(w->port, 0, &type, &space, &formatted)) != 0 ||
      type != (ps1 ? MC_TYPE_PSX : MC_TYPE_PS2) || !formatted || space < 0 ||
      (ps1 && space > 15)) return changed;
  w->freeKB = (unsigned)space * (ps1 ? 8 : 1);
  w->rows = finish(mcGetDir(w->port, 0, "/*", 0, ROOT_LIMIT + 1, w->roots));
  if (w->rows < 0 || w->rows > ROOT_LIMIT || (ps1 && w->rows > 15)) return readError;
  // A torn PS1 directory update can leave an orphaned continuation block.
  // MCMAN exposes file sizes and free blocks, not the raw links. Refuse
  // deletion and restore when those counts cannot describe an intact card.
  if (ps1) {
    unsigned blocks = (unsigned)space;
    for (int i = 0; i < w->rows; ++i) {
      const sceMcTblGetDir *row = &w->roots[i];
      unsigned bytes = row->FileSizeByte;
      if ((row->AttrFile & MC_ATTR_OBJECT) != MC_ATTR_FILE ||
          !bytes || bytes > 15 * PS1_BLOCK || bytes % PS1_BLOCK)
        return "Cannot verify PS1 save sizes. Use another card.";
      blocks += bytes / PS1_BLOCK;
    }
    if (blocks != 15) return "PS1 block counts disagree. Use another card.";
  }
  int found = 0;
  for (int i = 0; name && i < w->rows; ++i) {
    const sceMcTblGetDir *row = &w->roots[i];
    if (strncasecmp((const char *)row->EntryName, name, 32)) continue;
    if (!mustExist) return collision;
    if (++found != 1 || strncmp((const char *)row->EntryName, name, 32) ||
        (row->AttrFile & MC_ATTR_OBJECT) != (ps1 ? MC_ATTR_FILE : MC_ATTR_SUBDIR) ||
        (ps1 && row->FileSizeByte != size)) return changed;
  }
  return found == mustExist ? writeCheck(w) : changed;
}

// Include entries that do not show up in the save browser. Never fingerprint
// the unused bytes of a DMA row or depend on null termination at byte 32.
static SaveTargetCheck writeSnapshotExcept(const SaveWrite *w, const char *except) {
  unsigned hash = saveFingerprint(2166136261u, &w->card->platform, sizeof(int));
  hash = saveFingerprint(hash, &w->port, sizeof(w->port));
  if (!except) hash = saveFingerprint(hash, &w->freeKB, sizeof(w->freeKB));
  unsigned count = 0;
  for (int i = 0; i < w->rows; ++i) {
    const sceMcTblGetDir *row = &w->roots[i];
    const char *name = (const char *)row->EntryName;
    if (!strncmp(name, ".", 2) || !strncmp(name, "..", 3)) continue;
    if (except && !strncmp(name, except, 32)) continue;
    ++count;
    hash = saveFingerprint(hash, name, strnlen(name, 32));
    hash = saveFingerprint(hash, &row->AttrFile, sizeof(row->AttrFile));
    hash = saveFingerprint(hash, &row->FileSizeByte, sizeof(row->FileSizeByte));
    hash = saveFingerprint(hash, &row->_Create, 8);
    hash = saveFingerprint(hash, &row->_Modify, 8);
    if (except) hash = saveFingerprint(hash, &row->Reserve2, sizeof(row->Reserve2));
  }
  return (SaveTargetCheck){hash ? hash : 1, count};
}

static SaveTargetCheck writeSnapshot(const SaveWrite *w) {
  return writeSnapshotExcept(w, NULL);
}

static const char *writeCheckSnapshot(SaveWrite *w, const SaveTargetCheck *expected, const char *name) {
  if (!expected || !expected->signature) return changed;
  const char *error = writeRootCheck(w, name, 0, 0);
  if (error) return error;
  SaveTargetCheck now = writeSnapshot(w);
  return now.signature == expected->signature && now.nonempty == expected->nonempty ? NULL : changed;
}

const char *savePhysicalUnchanged(const SaveCard *to, const SaveTargetCheck *check) {
  if (!writeTarget(to)) return changed;
  SaveWrite *w = writeBegin(to);
  if (!w) return noMemory;
  const char *error = writeCheckSnapshot(w, check, NULL);
  free(w);
  return error;
}

const char *savePhysicalReady(const SaveCard *to, const SaveEntry *entry, SaveTargetCheck *check) {
  if (!check) return changed;
  *check = (SaveTargetCheck){0};
  if (!writeTarget(to) || !entry || !entry->copyable || !entry->bytes || entry->bytes > MAX_BYTES ||
      !writeName(entry->name, to->platform == LUNA_VMC_PS1 ? 20 : 31)) return notSupported;
  SaveWrite *w = writeBegin(to);
  if (!w) return noMemory;
  const char *error = writeRootCheck(w, entry->name, 0, 0);
  if (!error && (entry->bytes + 1023) / 1024 > w->freeKB) error = fullCard;
  if (!error) *check = writeSnapshot(w);
  free(w);
  return error;
}

static void writeAdvance(SaveWrite *w, unsigned bytes) {
  w->done += bytes;
  if (w->progress) {
    unsigned percent = (unsigned)((uint64_t)w->done * 99 / (2 * w->total));
    w->progress(percent > 99 ? 99 : percent);
  }
}

static const char *writePayload(SaveWrite *w, const char *path, const unsigned char *data, unsigned bytes) {
  const char *error = writeCheck(w);
  if (error) return error;
  w->started = 1;
  int fd = finish(mcOpen(w->port, 0, path, sceMcFileCreateFile | MC_ATTR_WRITEABLE));
  if (fd < 0) return "Could not create the memory card file.";
  while (!error && bytes) {
    unsigned n = bytes > 4096 ? 4096 : bytes;
    if (finish(mcWrite(fd, data, n)) != (int)n) error = "Memory card write failed.";
    else {
      bytes -= n;
      data += n;
      writeAdvance(w, n);
    }
  }
  if (!error && finish(mcFlush(fd))) error = "Could not flush the memory card file.";
  if (finish(mcClose(fd)) && !error) error = "Could not close the memory card file.";
  return error ? error : writeCheck(w);
}

static const char *writeCompare(SaveWrite *w, const char *path, const unsigned char *data, unsigned bytes) {
  const char *error = writeCheck(w);
  if (error) return error;
  int fd = finish(mcOpen(w->port, 0, path, MC_ATTR_READABLE));
  if (fd < 0) return readError;
  while (!error && bytes) {
    unsigned n = bytes > sizeof(w->compare) ? sizeof(w->compare) : bytes;
    if (finish(mcRead(fd, w->compare, n)) != (int)n || memcmp(w->compare, data, n))
      error = "Memory card verification failed.";
    else {
      bytes -= n;
      data += n;
      writeAdvance(w, n);
    }
  }
  if (finish(mcClose(fd)) && !error) error = readError;
  return error ? error : writeCheck(w);
}

static const char *writeStage(SaveWrite *w, const SaveEntry *entry,
                              const char *(*readFile)(SaveSource *, unsigned, unsigned, void *, unsigned)) {
  const SaveSource *source = w->source;
  const int ps1 = w->card->platform == LUNA_VMC_PS1;
  if (!source->count || source->count > FILE_LIMIT || !saveAllowed(source->folder.mode) ||
      strcmp(source->folder.name, entry->name) || !writeName(entry->name, ps1 ? 20 : 31))
    return notSupported;
  if (ps1) {
    if (source->count != 1 || entry->bytes > 15 * PS1_BLOCK || entry->bytes % PS1_BLOCK)
      return notSupported;
  } else if (!saveGameFolder(entry->name) || (source->folder.mode & 0x1030) != MC_ATTR_SUBDIR ||
             source->folder.attr) return notSupported;

  unsigned capacity = 0;
  for (unsigned i = 0; i < source->count; ++i) {
    const SaveFile *f = &source->files[i];
    if (!f->bytes || f->bytes > MAX_BYTES - w->total || !saveAllowed(f->mode) ||
        !writeName(f->name, ps1 ? 20 : 31) ||
        (!ps1 && ((f->mode & 0x1030) != MC_ATTR_FILE || f->attr))) return notSupported;
    for (unsigned j = 0; j < i; ++j)
      if (!strcasecmp(f->name, source->files[j].name)) return notSupported;
    w->offset[i] = capacity;
    capacity += (f->bytes + 63) & ~63u;
    w->total += f->bytes;
  }
  if (w->total != entry->bytes) return changed;
  w->data = memalign(64, capacity);
  if (!w->data) return "Not enough memory to safely prepare this save.";
  for (unsigned i = 0; i < source->count; ++i) {
    unsigned bytes = source->files[i].bytes;
    for (unsigned at = 0; at < bytes;) {
      unsigned n = bytes - at > 4096 ? 4096 : bytes - at;
      const char *error = readFile(w->source, i, at, w->data + w->offset[i] + at, n);
      if (error) return error;
      at += n;
    }
  }
  if (ps1)
    return !memcmp(w->data, "SC", 2) && w->data[3] == w->total / PS1_BLOCK ? NULL : notSupported;

  int sys = saveIconFile(source, "icon.sys");
  if (sys < 0 || source->files[sys].bytes < 452) return notSupported;
  const unsigned char *header = w->data + w->offset[sys];
  if (!savePs2Header(header)) return notSupported;
  for (int offset = 260; offset <= 388; offset += 64) {
    int icon = saveIconFile(source, (const char *)header + offset);
    if (icon < 0 || icon == sys) return "A required memory card icon is missing.";
  }
  return NULL;
}

#include "save_write_ps1.inc"
#include "save_write_ps2.inc"

const char *savePhysicalCopy(const SaveCard *from, const SaveEntry *entry, const SaveCard *to,
                             LunaVmcProgress progress, const SaveTargetCheck *check) {
  if (!writeTarget(to) || !from || from->port != -1 || from->platform != to->platform ||
      !entry || !entry->copyable || !entry->bytes || entry->bytes > MAX_BYTES)
    return notSupported;
  SaveWrite *w = writeBegin(to);
  if (!w) return noMemory;
  const char *error = writeCheckSnapshot(w, check, entry->name);
  if (!error && (entry->bytes + 1023) / 1024 > w->freeKB) error = fullCard;
  if (!error) {
    w->progress = progress;
    w->source = calloc(1, sizeof(*w->source));
    error = w->source ? saveVmcOpen(from, entry, w->source) : noMemory;
    if (!error) {
      error = writeStage(w, entry, saveVmcRead);
      const char *closed = saveVmcClose(w->source);
      if (!error) error = closed;
    }
  }
  if (!error) error = writeCheckSnapshot(w, check, entry->name);
  if (!error) error = to->platform == LUNA_VMC_PS1 ? writePs1(w) : writePs2(w);
  free(w->data);
  free(w->source);
  free(w);
  if (!error && progress) progress(100);
  return error;
}
