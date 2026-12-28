// MCMAN links the 8 KiB blocks and maintains their directory checksums.
// PS1 rename does not refresh the checksum, so create the final name only
// after checking every directory entry, including saves the browser hides.
static const char *writePs1(SaveWrite *w) {
  const SaveFile *file = &w->source->files[0];
  if (strcmp(file->name, w->source->folder.name)) return notSupported;

  // writeCheckSnapshot just confirmed the name was absent and refreshed
  // freeKB. Unlike PS2, a root entry consumes no extra allocation unit.
  unsigned before = w->freeKB, needed = file->bytes / 1024;
  if (before < needed) return fullCard;
  char path[34];
  snprintf(path, sizeof(path), "/%s", file->name);
  const char *error = writePayload(w, path, w->data, file->bytes);
  if (!error) error = writeRootCheck(w, file->name, 1, file->bytes);
  if (!error && w->freeKB != before - needed) error = changed;
  if (!error) error = writeCompare(w, path, w->data, file->bytes);
  // An I/O failure can indicate removal. A delete by name might then
  // affect a different card, even when the previous create succeeded.
  if (error && w->started) return "Copy failed. A partial save may remain on the card.";
  return error;
}
