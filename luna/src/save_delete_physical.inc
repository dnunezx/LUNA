/* There is no transactional delete in MCMAN. Only the selected save is
 * backed up. Never retry a failed RPC, recurse, or remove an unknown file. */
static const char unsafeDelete[] = "Cannot safely back up and restore this save.";

int savePhysicalCanDelete(const SaveCard *card, const SaveEntry *entry) {
  if (!writeTarget(card) || !entry || !entry->copyable || !entry->deletable ||
      !entry->bytes || !entry->files || !saveDeleteName(entry->name) ||
      !saveGameFolder(entry->name)) return 0;
  if (card->platform == LUNA_VMC_PS1)
    return strlen(entry->name) <= 20 && entry->files == 1 &&
           !(entry->bytes % PS1_BLOCK) && entry->bytes <= 15 * PS1_BLOCK;
  return strlen(entry->name) <= 31 && entry->files <= FILE_LIMIT && entry->bytes <= MAX_BYTES;
}

static void deleteStageName(char stage[24], const char *name) {
  snprintf(stage, 24, "LUNA-%08X-DEL", saveFingerprint(2166136261u, name, strlen(name)));
}

static const char *deletePs2Inventory(SaveWrite *w, const char *name, unsigned first) {
  const char *error = checkPs2Inventory(w->card, w->source, name, first);
  return error ? error : writeCheck(w);
}

static void deleteFree(SaveWrite *w) {
  free(w->data);
  free(w->source);
  free(w);
}

static unsigned deletePayloadHash(const SaveWrite *w, const SaveEntry *entry) {
  unsigned hash = entry->signature;
  for (unsigned i = 0; i < w->source->count; ++i)
    hash = saveFingerprint(hash, w->data + w->offset[i], w->source->files[i].bytes);
  return hash ? hash : 1;
}

static const char *deleteOriginal(SaveWrite *w, const SaveEntry *entry, SaveTargetCheck *snapshot) {
  const char *error = writeRootCheck(w, entry->name, 1, entry->bytes);
  if (error) return error;
  *snapshot = writeSnapshot(w);
  if (w->card->platform == LUNA_VMC_PS2) {
    // Restore uses the same-directory TMP stage and requires XMCSERV.
    char stage[24], restore[24];
    deleteStageName(stage, entry->name);
    snprintf(restore, sizeof(restore), "LUNA-%08X-TMP",
             saveFingerprint(2166136261u, entry->name, strlen(entry->name)));
    for (int i = 0; i < w->rows; ++i) {
      const char *name = (const char *)w->roots[i].EntryName;
      if (!strncasecmp(name, stage, 32) || !strncasecmp(name, restore, 32))
        return "A temporary LUNA folder already exists. Check the card first.";
    }
    if (finish(mcGetEntSpace(w->port, 0, "/")) < 0) return unsafeDelete;
    return writeCheck(w);
  }
  return NULL;
}

static int deleteSame(SaveTargetCheck a, SaveTargetCheck b) {
  return a.signature == b.signature && a.nonempty == b.nonempty;
}

const char *savePhysicalDeleteReady(const SaveCard *card, SaveEntry *entry, SaveTargetCheck *check) {
  if (entry) entry->deletePayload = 0;
  if (!check) return changed;
  *check = (SaveTargetCheck){0};
  if (!savePhysicalCanDelete(card, entry)) return unsafeDelete;
  SaveWrite *w = writeBegin(card);
  if (!w) return noMemory;
  SaveTargetCheck before, after;
  const char *error = deleteOriginal(w, entry, &before);
  if (!error) {
    w->source = calloc(1, sizeof(*w->source));
    error = w->source ? savePhysicalOpen(card, entry, w->source) : noMemory;
  }
  if (!error) {
    const int ps1 = card->platform == LUNA_VMC_PS1;
    const SaveSource *source = w->source;
    if (!deleteSupported(&source->folder, ps1)) error = unsafeDelete;
    for (unsigned i = 0; !error && i < source->count; ++i)
      if (!deleteSupported(&source->files[i], ps1)) error = unsafeDelete;
    if (!error) error = writeStage(w, entry, savePhysicalRead);
    const char *closed = savePhysicalClose(w->source);
    if (!error) error = closed;
    if (!error) {
      int sys = ps1 ? 0 : saveIconFile(source, "icon.sys");
      if (sys < 0) error = unsafeDelete;
      else {
        char title[96] = {0};
        saveTitle(title, w->data + w->offset[sys] + (ps1 ? 4 : 192));
        if (memcmp(title, entry->title, sizeof(title)) ||
            (!ps1 && memcmp(source->folder.created, entry->created, 8))) error = changed;
      }
    }
  }
  if (!error) error = deleteOriginal(w, entry, &after);
  if (!error && !deleteSame(before, after)) error = changed;
  if (!error) {
    entry->deletePayload = deletePayloadHash(w, entry);
    *check = after;
  }
  deleteFree(w);
  return error;
}

static const char *deleteCompare(SaveWrite *w, const char *name, unsigned i) {
  const SaveFile *file = &w->source->files[i];
  char path[68];
  if (w->card->platform == LUNA_VMC_PS1) snprintf(path, sizeof(path), "/%s", name);
  else snprintf(path, sizeof(path), "/%s/%s", name, file->name);
  return writeCompare(w, path, w->data + w->offset[i], file->bytes);
}

/* Reading a large physical save can take time. Reopen the backup afterwards
 * and compare against the bytes already prepared for restoration. */
static const char *deleteCheckArchive(SaveWrite *w, const SaveCard *blank, const SaveEntry *archived) {
  SaveSource *copy = calloc(1, sizeof(*copy));
  if (!copy) return noMemory;
  const char *error = saveVmcOpen(blank, archived, copy);
  if (!error) {
    if (copy->count != w->source->count ||
        memcmp(&copy->folder, &w->source->folder, sizeof(SaveFile)) ||
        memcmp(copy->files, w->source->files, copy->count * sizeof(SaveFile))) error = changed;
    for (unsigned i = 0; !error && i < copy->count; ++i) {
      for (unsigned at = 0; at < copy->files[i].bytes;) {
        unsigned n = copy->files[i].bytes - at;
        if (n > sizeof(w->compare)) n = sizeof(w->compare);
        error = saveVmcRead(copy, i, at, w->compare, n);
        if (!error && memcmp(w->compare, w->data + w->offset[i] + at, n)) error = changed;
        if (error) break;
        at += n;
      }
    }
    const char *closed = saveVmcClose(copy);
    if (!error) error = closed;
  }
  free(copy);
  return error ? "Backup unavailable or changed. Nothing was deleted." : NULL;
}

static const char *deletePs1(SaveWrite *w, SaveTargetCheck siblings) {
  unsigned expectedFree = w->freeKB + w->total / 1024;
  const char *name = w->source->folder.name;
  char path[34];
  snprintf(path, sizeof(path), "/%s", name);
  if (expectedFree > 15 * 8) return changed;
  if (finish(mcDelete(w->port, 0, path)) || writeRootCheck(w, name, 0, 0) ||
      w->freeKB != expectedFree || !deleteSame(siblings, writeSnapshotExcept(w, name)))
    return "PS1 deletion could not be confirmed. Check the card before restoring.";
  return NULL;
}

/* Validate the complete set still expected under the renamed directory.
 * No recursive traversal, wildcard delete, or guessed recovery action. */
static const char *deleteRemaining(SaveWrite *w, const char *stage, SaveTargetCheck siblings,
                                   unsigned first) {
  const SaveSource *source = w->source;
  const char *error = writeRootCheck(w, stage, 1, 0);
  if (error || !deleteSame(siblings, writeSnapshotExcept(w, stage))) return changed;
  for (int i = 0; i < w->rows; ++i) {
    const sceMcTblGetDir *row = &w->roots[i];
    if (strncmp((const char *)row->EntryName, stage, 32)) continue;
    if (row->Reserve2 || row->AttrFile != source->folder.mode ||
        memcmp(&row->_Create, source->folder.created, 8)) return changed;
  }
  char pattern[36];
  snprintf(pattern, sizeof(pattern), "/%s/*", stage);
  int rows = finish(mcGetDir(w->port, 0, pattern, 0, FILE_LIMIT + 3, w->roots));
  if (rows < 0 || (unsigned)rows > source->count - first + 2) return changed;
  unsigned char seen[FILE_LIMIT] = {0};
  unsigned count = 0;
  for (int r = 0; r < rows; ++r) {
    const sceMcTblGetDir *row = &w->roots[r];
    const char *name = (const char *)row->EntryName;
    if (!strncmp(name, ".", 2) || !strncmp(name, "..", 3)) continue;
    unsigned i = first;
    while (i < source->count && strncmp(name, source->files[i].name, 32)) ++i;
    if (i == source->count || seen[i] || row->Reserve2 ||
        row->FileSizeByte != source->files[i].bytes || !ps2InfoMatches(row, &source->files[i]))
      return changed;
    seen[i] = 1;
    ++count;
  }
  if (count + first != source->count) return changed;
  return deletePs2Inventory(w, stage, first);
}

static const char *deletePs2(SaveWrite *w, SaveTargetCheck siblings, LunaVmcProgress progress) {
  const char *name = w->source->folder.name;
  char stage[24], path[68];
  deleteStageName(stage, name);
  snprintf(path, sizeof(path), "/%s", name);
  const char *interrupted = "Deletion interrupted. A LUNA folder may remain. Keep the backup.";
  if (finish(mcRename(w->port, 0, path, stage))) return interrupted;
  unsigned count = w->source->count;
  for (unsigned i = 0; i <= count; ++i) {
    if (i && progress) progress(90 + 9 * i / count);
    if (deleteRemaining(w, stage, siblings, i)) return interrupted;
    if (i < count) {
      if (deleteCompare(w, stage, i)) return interrupted;
      snprintf(path, sizeof(path), "/%s/%s", stage, w->source->files[i].name);
    } else snprintf(path, sizeof(path), "/%s", stage);
    if (finish(mcDelete(w->port, 0, path))) return interrupted;
  }
  if (writeRootCheck(w, stage, 0, 0) || !deleteSame(siblings, writeSnapshotExcept(w, stage)))
    return "PS2 deletion could not be confirmed. Check the card before restoring.";
  return NULL;
}

const char *savePhysicalDelete(const SaveCard *card, const SaveEntry *entry,
                               const SaveTargetCheck *check, const SaveCard *blank,
                               LunaVmcProgress progress, int *backedUp) {
  if (!backedUp) return unsafeDelete;
  *backedUp = 0;
  if (!savePhysicalCanDelete(card, entry) || !entry->deletePayload ||
      !check || !check->signature || !blank || blank->port != -1 ||
      card->platform != blank->platform) return unsafeDelete;
  if (progress) progress(0);
  SaveEntry fresh = *entry, archived;
  SaveTargetCheck now;
  const char *error = savePhysicalDeleteReady(card, &fresh, &now);
  if (error) return error;
  if (!deleteSame(*check, now) || fresh.deletePayload != entry->deletePayload) return changed;
  error = savePhysicalDeleteBackup(card, entry, blank, progress, &archived);
  if (error) return error;
  *backedUp = 1;
  if (progress) progress(80);
  SaveWrite *w = writeBegin(card);
  if (!w) return noMemory;
  w->source = calloc(1, sizeof(*w->source));
  if (!w->source) { deleteFree(w); return noMemory; }

  // Run the actual restore staging path. Keep those exact bytes for
  // comparison before renaming and again before deleting each PS2 file.
  if (progress) progress(90);
  error = saveVmcOpen(blank, &archived, w->source);
  if (!error) {
    error = writeStage(w, &archived, saveVmcRead);
    const char *closed = saveVmcClose(w->source);
    if (!error) error = closed;
  }
  if (!error && deletePayloadHash(w, entry) != entry->deletePayload) error = changed;
  if (error) {
    *backedUp = 0;
    deleteFree(w);
    return error;
  }
  error = deleteOriginal(w, entry, &now);
  if (!error && !deleteSame(*check, now)) error = changed;
  if (!error && card->platform == LUNA_VMC_PS2) {
    error = ps2VerifyDirectory(w, entry->name);
    if (!error) error = deletePs2Inventory(w, entry->name, 0);
  }
  for (unsigned i = 0; !error && i < w->source->count; ++i)
    error = deleteCompare(w, entry->name, i);
  if (!error) {
    error = deleteCheckArchive(w, blank, &archived);
    if (error) *backedUp = 0;
  }
  if (!error) error = deleteOriginal(w, entry, &now);
  if (!error && !deleteSame(*check, now)) error = changed;
  if (!error) {
    SaveTargetCheck siblings = writeSnapshotExcept(w, entry->name);
    error = card->platform == LUNA_VMC_PS1 ? deletePs1(w, siblings) :
                                            deletePs2(w, siblings, progress);
  }
  deleteFree(w);
  if (!error && progress) progress(100);
  return error;
}
