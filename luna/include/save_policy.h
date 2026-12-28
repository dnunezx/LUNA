#ifndef LUNA_SAVE_POLICY_H
#define LUNA_SAVE_POLICY_H

#include <string.h>
#include "save_manager.h"

/* Nonstandard saves may be viewed. Only offer transfers for ordinary PS2
 * game folders so that system data and applications cannot be imported. */
static inline int saveGameFolder(const char *name) {
  if (name[0] != 'B' || strlen(name) < 12 || name[6] != '-') return 0;
  for (int i = 1; i < 6; ++i) if (name[i] < 'A' || name[i] > 'Z') return 0;
  for (int i = 7; i < 12; ++i) if (name[i] < '0' || name[i] > '9') return 0;
  return 1;
}

static inline int saveAllowed(unsigned mode) {
  /* Require read permission, reject copy protection, PDA and hidden bits.
   * MCMAN and raw PS2 card records use the same attribute bits. */
  return (mode & (0x0001u | 0x0008u | 0x0800u | 0x2000u)) == 1;
}

static inline int saveDeleteAllowed(unsigned mode) {
  return saveAllowed(mode) && (mode & 2u); /* Also require write permission. */
}

static inline int saveDeleteName(const char *name) {
  size_t n = strnlen(name, 33);
  if (!n || n > 32 || !strcmp(name, ".") || !strcmp(name, "..")) return 0;
  for (size_t i = 0; i < n; ++i) {
    unsigned char ch = name[i];
    if (ch < 32 || ch == 127 || strchr("/\\:*?", ch)) return 0;
  }
  return 1;
}

static inline int savePs2Header(const unsigned char *header) {
  return !memcmp(header, "PS2D\0\0", 6); // icon.sys type 0, saved data
}

static inline unsigned saveFingerprint(unsigned hash, const void *memory, unsigned bytes) {
  const unsigned char *p = memory;
  while (bytes--) hash = (hash ^ *p++) * 16777619u;
  return hash;
}

/* Only follow exact names in the already validated save directory. Never
 * construct a card path directly from the filename field of icon.sys. */
static inline int saveIconFile(const SaveSource *source, const char *name) {
  if (!*name || strnlen(name, 33) > 32) return -1;
  for (unsigned i = 0; i < source->count; ++i)
    if ((source->files[i].mode & 1) && !strcmp(name, source->files[i].name)) return (int)i;
  return -1;
}

static inline int saveIconData(SaveSource *source, int platform, int pose,
                               unsigned char *data, unsigned capacity,
                               const char *(*readFile)(SaveSource *, unsigned, unsigned, void *, unsigned)) {
  if (platform == LUNA_VMC_PS1) {
    if (capacity < 512 || !source->count || source->files[0].bytes < 512 ||
        readFile(source, 0, 0, data, 512) || memcmp(data, "SC", 2)) return 0;
    return 512;
  }
  /* Normal, copy and delete are consecutive 64-byte fields. A missing
   * special pose falls back directly to normal, never to another action. */
  int sys = saveIconFile(source, "icon.sys");
  char names[192] = {0};
  if (sys < 0 || source->files[sys].bytes < 324) return 0;
  if ((unsigned)pose > SAVE_ICON_DELETE || source->files[sys].bytes < 324u + 64u*pose) pose = 0;
  if (readFile(source, sys, 260, names, 64*(pose+1))) return 0;
  for (int variant = pose; variant >= 0; variant = variant ? 0 : -1) {
    int index = saveIconFile(source, names + variant * 64);
    if (index < 0 || index == sys) continue;
    unsigned bytes = source->files[index].bytes;
    if (!bytes || bytes > capacity) continue;
    unsigned offset = 0;
    while (offset < bytes) {
      unsigned part = bytes - offset;
      if (part > 4096) part = 4096; /* raw VMC reader's per-call limit */
      if (readFile(source, index, offset, data + offset, part)) break;
      offset += part;
    }
    if (offset == bytes) return (int)bytes;
  }
  return 0;
}

#endif
