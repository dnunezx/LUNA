// Per-volume VCD artwork IDs only. Discovery, playlist parsing and launch
// validation still use the live media. No pointers survive this scan.
typedef struct {
  uint32_t bytes;
  unsigned char modified[8];
} VcdStamp;

typedef struct {
  VcdStamp stamp;
  char id[12];
  uint32_t length;
} VcdRecord;

typedef struct {
  Target *target;
  VcdRecord record;
} VcdCandidate;

struct VcdCatalog {
  VcdCandidate *items;
  unsigned count, capacity, valid;
  int disabled, dirty;
};

static int ps1Volume(const struct DeviceMapEntry *device) {
  const char *path = device->mountpoint;
  unsigned root = lunaPsxRootLength(path);
  if (!root || (path[root] && path[root] != '/')) return 0;
  if (device->mode == MODE_HDL) return root == 5 && device->index == 0;
  if (device->mode == MODE_UDPFS) return root == 7 && device->index == 0;
  if (device->mode == MODE_MMCE)
    return !strncmp(path, "mmce", 4) && path[4] - '0' == device->index;
  if (strncmp(path, "mass", 4)) return 0;
  if (device->mode == MODE_ATA) return device->index == 0;
  return (device->mode == MODE_USB || device->mode == MODE_MX4SIO ||
          device->mode == MODE_ILINK) && device->index <= 1;
}

static void rememberVcd(VcdCatalog *catalog, Target *target, VcdStamp stamp) {
  if (catalog->disabled || !stamp.bytes) return;
  if (catalog->count == catalog->capacity) {
    unsigned capacity = catalog->capacity ? catalog->capacity * 2 : 64;
    VcdCandidate *items = capacity <= 65536 ?
        realloc(catalog->items, capacity * sizeof(*items)) : NULL;
    if (!items) {
      // The ordinary scan can still identify every title without a catalog.
      free(catalog->items);
      *catalog = (VcdCatalog){.disabled = 1};
      return;
    }
    catalog->items = items;
    catalog->capacity = capacity;
  }
  catalog->items[catalog->count++] = (VcdCandidate){.target = target, .record.stamp = stamp};
}

static int compareVcdPaths(const void *left, const void *right) {
  const VcdCandidate *a = left, *b = right;
  return strcmp(a->target->fullPath, b->target->fullPath);
}

// The volume prefix may change when another drive is plugged in.
static const char *vcdPath(const VcdCandidate *item) {
  const char *path = item->target->fullPath;
  return path + strlen(item->target->device->mountpoint);
}

static uint32_t vcdChecksum(uint32_t sum, const void *data, size_t size) {
  const unsigned char *bytes = data;
  while (size--) sum = (sum ^ *bytes++) * 16777619u;
  return sum;
}

static int validVcdId(const char id[12]) {
  if (id[11]) return 0;
  if (!memcmp(id, "PSX", 3) && strspn(id + 3, "0123456789ABCDEF") == 8) return 1;
  return strspn(id, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") == 4 && id[4] == '_' &&
         strspn(id + 5, "0123456789") == 3 && id[8] == '.' &&
         strspn(id + 9, "0123456789") == 2;
}

typedef struct {
  char magic[4];
  uint32_t count;
} VcdHeader;

// VCD3 refreshes cached IDs after unifying VCD and CUE boot serial parsing.
// Stream the sorted file against this scan's sorted candidates. The file
// never supplies a target, an allocation size, or a path to open.
static int readVcdCatalog(FILE *file, VcdCatalog *catalog) {
  VcdHeader header;
  if (fread(&header, sizeof(header), 1, file) != 1 ||
      memcmp(header.magic, "VCD3", 4) || header.count > 65536) return -1;
  uint32_t sum = vcdChecksum(2166136261u, &header, sizeof(header));
  unsigned next = 0;
  for (unsigned i = 0; i < header.count; i++) {
    VcdRecord record;
    char path[PATH_MAX + 1];
    if (fread(&record, sizeof(record), 1, file) != 1 ||
        !record.length || record.length > PATH_MAX || !validVcdId(record.id) ||
        fread(path, 1, record.length, file) != record.length ||
        memchr(path, 0, record.length)) return -1;
    path[record.length] = 0;
    sum = vcdChecksum(sum, &record, sizeof(record));
    sum = vcdChecksum(sum, path, record.length);
    while (next < catalog->count && strcmp(vcdPath(&catalog->items[next]), path) < 0)
      next++;
    if (next == catalog->count) continue;
    VcdCandidate *item = &catalog->items[next];
    if (!strcmp(vcdPath(item), path)) {
      if (!memcmp(&record.stamp, &item->record.stamp, sizeof(record.stamp)))
        memcpy(item->record.id, record.id, sizeof(record.id));
      next++;
    }
  }
  uint32_t saved;
  if (fread(&saved, sizeof(saved), 1, file) != 1 || saved != sum ||
      fgetc(file) != EOF || ferror(file)) return -1;
  return (int)header.count;
}

static int writeVcdCatalog(FILE *file, const VcdCatalog *catalog, unsigned count) {
  VcdHeader header = {.magic = "VCD3", .count = count};
  uint32_t sum = vcdChecksum(2166136261u, &header, sizeof(header));
  if (fwrite(&header, sizeof(header), 1, file) != 1) return -1;
  for (unsigned i = 0; i < catalog->count; i++) {
    const VcdCandidate *item = &catalog->items[i];
    if (!item->target) continue;
    const char *path = vcdPath(item);
    VcdRecord record = item->record;
    record.length = strlen(path);
    if (fwrite(&record, sizeof(record), 1, file) != 1 ||
        fwrite(path, 1, record.length, file) != record.length) return -1;
    sum = vcdChecksum(sum, &record, sizeof(record));
    sum = vcdChecksum(sum, path, record.length);
  }
  return fwrite(&sum, sizeof(sum), 1, file) == 1 ? 0 : -1;
}

static void storeVcdCatalog(const VcdCatalog *catalog, const char *root) {
  char directory[PATH_MAX], path[PATH_MAX], stage[PATH_MAX];
  if (buildConfigFilePath(path, sizeof(path), root, "/ps1ids.bin") ||
      buildConfigFilePath(directory, sizeof(directory), root, NULL) ||
      buildConfigFilePath(stage, sizeof(stage), root, "/ps1ids.bin.tmp")) return;
  struct stat st;
  if (stat(directory, &st) && mkdir(directory, 0777)) return;
  FILE *file = fopen(stage, "wb");
  if (!file) return;
  int failed = writeVcdCatalog(file, catalog, catalog->valid) || fflush(file);
  if (fclose(file)) failed = 1;
  // BDM may require removing the old name first. A lost cache is a cold
  // scan, never a reason to use an uncommitted stage or omit a game.
  if (!failed) {
    remove(path);
    if (!rename(stage, path)) return;
  }
  remove(stage);
}

// Resolve every ID before grouping playlists. Sorting the temporary pointers
// leaves discovery order (including ties in the library sort) unchanged.
static int resolveVcdCatalog(VcdCatalog *catalog, TargetList *titles,
                             const struct DeviceMapEntry *device) {
  char path[PATH_MAX];
  if (!catalog->count) {
    // A manual refresh of an empty drive must also retire stale IDs.
    if (!catalog->disabled && device->rescan &&
        !buildConfigFilePath(path, sizeof(path), device->mountpoint, "/ps1ids.bin")) {
      struct stat st;
      catalog->dirty = stat(path, &st) == 0 && S_ISREG(st.st_mode);
    }
    return 0;
  }
  qsort(catalog->items, catalog->count, sizeof(*catalog->items), compareVcdPaths);
  int previous = -1;
  if (!device->rescan && !buildConfigFilePath(path, sizeof(path), device->mountpoint, "/ps1ids.bin")) {
    FILE *file = fopen(path, "rb");
    if (file) {
      previous = readVcdCatalog(file, catalog);
      if (fclose(file)) previous = -1;
    }
  }
  int result = 0;
  unsigned hits = 0;
  for (unsigned i = 0; i < catalog->count; i++) {
    VcdCandidate *item = &catalog->items[i];
    char *id = item->record.id;
    if (previous >= 0 && id[0]) {
      hits++;
    } else {
      const char *error = lunaPsxDiscInfo(item->target->fullPath, id);
      if (error) {
        if (!strcmp(error, "disc-memory")) return -ENOMEM;
        if (!strcmp(error, "disc-open") || !strcmp(error, "disc-read")) result = TITLE_SCAN_PARTIAL;
        freeTarget(titles, item->target);
        item->target = NULL;
        continue;
      }
    }
    item->target->id = strdup(id);
    if (!item->target->id) return -ENOMEM;
    catalog->valid++;
  }
  catalog->dirty = device->rescan || hits != catalog->valid || previous > (int)hits;
  return result;
}
