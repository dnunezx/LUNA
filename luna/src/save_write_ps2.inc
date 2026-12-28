// Only publish a verified, newly created directory. A lost RPC may have
// succeeded on the card, so never retry a mutation or delete a failed stage.
static const char *ps2WriteInfo(SaveWrite *w, const char *path, const SaveFile *file) {
  const char *error = writeCheck(w);
  if (error) return error;
  sceMcTblGetDir info = {0};
  info.AttrFile = file->mode;
  memcpy(&info._Create, file->created, 8);
  memcpy(&info._Modify, file->modified, 8);
  unsigned flags = sceMcFileInfoCreate | sceMcFileInfoModify | sceMcFileInfoAttr;
  if (finish(mcSetFileInfo(w->port, 0, path, &info, flags)))
    return "Could not set the PS2 save dates or permissions.";
  return NULL;
}

static int ps2InfoMatches(const sceMcTblGetDir *row, const SaveFile *file) {
  // MCMAN manages the created/closed bits. Byte 0 of each time is reserved.
  return !((row->AttrFile ^ file->mode) & ~0x0480u) &&
         !memcmp((const unsigned char *)&row->_Create + 1, file->created + 1, 7) &&
         !memcmp((const unsigned char *)&row->_Modify + 1, file->modified + 1, 7);
}

static const char *ps2VerifyDirectory(SaveWrite *w, const char *name) {
  const SaveSource *source = w->source;
  const char *error = writeRootCheck(w, name, 1, 0);
  if (error) return error;
  const char *bad = "The PS2 save directory failed verification.";
  int found = 0;
  for (int i = 0; i < w->rows; ++i) {
    const sceMcTblGetDir *row = &w->roots[i];
    if (strncmp((const char *)row->EntryName, name, 32)) continue;
    if (found || !ps2InfoMatches(row, &source->folder)) return bad;
    found = 1;
  }
  if (!found) return bad;

  char pattern[36];
  snprintf(pattern, sizeof(pattern), "/%s/*", name);
  int rows = finish(mcGetDir(w->port, 0, pattern, 0, source->count + 3, w->roots));
  if (rows < 0 || (unsigned)rows > source->count + 2) return bad;
  unsigned char seen[FILE_LIMIT] = {0};
  unsigned matched = 0;
  for (int i = 0; i < rows; ++i) {
    const sceMcTblGetDir *row = &w->roots[i];
    const char *child = (const char *)row->EntryName;
    if (!strncmp(child, ".", 2) || !strncmp(child, "..", 3)) continue;
    unsigned j = 0;
    while (j < source->count && strncmp(child, source->files[j].name, 32)) ++j;
    if (j == source->count || seen[j] || row->FileSizeByte != source->files[j].bytes ||
        !ps2InfoMatches(row, &source->files[j])) return bad;
    seen[j] = 1;
    ++matched;
  }
  return matched == source->count ? writeCheck(w) : bad;
}

static const char *writePs2(SaveWrite *w) {
  const SaveSource *source = w->source;
  const char *name = source->folder.name;
  const char *error = writeRootCheck(w, name, 0, 0);
  if (error) return error;
  // mcGetEntSpace and same-directory mcRename both require XMCSERV.
  int slots = finish(mcGetEntSpace(w->port, 0, "/"));
  if (slots < 0) return "Cannot safely stage a save on this PS2 card.";
  // Each cluster holds two directory entries. Include both dot entries.
  unsigned needed = (source->count + 3) / 2 + (slots == 0);
  for (unsigned i = 0; i <= source->count; ++i) {
    const SaveFile *file = i == source->count ? &source->folder : &source->files[i];
    // mcGetDir cannot verify extended attributes. Only support standard modes.
    if (file->attr || (file->mode & ~0x84b7u))
      return "This save uses unsupported PS2 card attributes.";
    if (i < source->count) needed += (file->bytes + 1023) / 1024;
  }
  char stage[24], path[68];
  snprintf(stage, sizeof(stage), "/LUNA-%08X-TMP", saveFingerprint(2166136261u, name, strlen(name)));
  error = writeRootCheck(w, stage + 1, 0, 0);
  if (error == collision) return "A temporary LUNA folder already exists. Check the card before retrying.";
  if (error) return error;
  if (w->rows >= ROOT_LIMIT) return "Too many entries to verify a new save on this card.";
  if (needed > w->freeKB) return fullCard;
  w->started = 1;
  if (finish(mcMkDir(w->port, 0, stage))) return "Could not create the temporary PS2 save folder.";

  // An incomplete stage should not look like a finished save in the browser.
  for (int icons = 0; icons < 2; ++icons) {
    for (unsigned i = 0; i < source->count; ++i) {
      const SaveFile *file = &source->files[i];
      if ((!strcmp(file->name, "icon.sys")) != icons) continue;
      snprintf(path, sizeof(path), "%s/%s", stage, file->name);
      // MCMAN's create flag can truncate an existing file.
      if (finish(mcGetDir(w->port, 0, path, 0, 1, w->roots)) != 0)
        return "Cannot safely create this PS2 save file.";
      error = writePayload(w, path, w->data + w->offset[i], file->bytes);
      if (!error) error = ps2WriteInfo(w, path, file);
      if (error) return error;
    }
  }
  error = ps2WriteInfo(w, stage, &source->folder);
  if (!error) error = ps2VerifyDirectory(w, stage + 1);
  if (error) return error;
  for (unsigned i = 0; i < source->count; ++i) {
    const SaveFile *file = &source->files[i];
    snprintf(path, sizeof(path), "%s/%s", stage, file->name);
    error = writeCompare(w, path, w->data + w->offset[i], file->bytes);
    if (error) return error;
  }

  error = writeRootCheck(w, name, 0, 0);
  if (error) return error;
  // The new name is a basename. MCMAN checks again for a collision on-card.
  if (finish(mcRename(w->port, 0, stage, name)) || ps2VerifyDirectory(w, name))
    return "Could not confirm the PS2 save. Reopen the card to check it.";
  return NULL;
}
