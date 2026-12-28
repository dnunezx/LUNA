/* LUNA virtual card bridge. Save files are streamed, never buffered as a
 * whole card. Only a private, verified duplicate receives individual writes. */
#include "save_reader.h"
#include "save_policy.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <io_common.h>

static const char noMemory[] = "Not enough memory to read saves.";
static const char changed[] = "The card changed. Reopen the memory card.";
static const char readError[] = "Could not read the virtual memory card.";
static const char invalid[] = "The memory card filesystem is damaged or unsupported.";

typedef struct {
  const char *path;
  int fd, editing;
  iox_stat_t stamp;
  nxv_workspace *work;
  nxv_card *card;
  nxv_info info;
  nxv_save_ref save;
  nxv_file_ref file;
  unsigned rows[128], current;
} Image;

static int sameImage(const char *path, const iox_stat_t *before) {
  iox_stat_t now;
  return fileXioGetStat(path, &now) >= 0 && FIO_S_ISREG(now.mode) && !now.hisize &&
         now.size == before->size && !memcmp(now.mtime, before->mtime, 8);
}

static int transfer(int fd, unsigned offset, void *data, unsigned size, int writing) {
  if (fileXioLseek(fd, offset, FIO_SEEK_SET) != (int)offset) return -1;
  unsigned done = 0;
  while (done < size) {
    unsigned char *p = (unsigned char *)data + done;
    int n = writing ? fileXioWrite(fd, p, size - done) : fileXioRead(fd, p, size - done);
    if (n <= 0 || (unsigned)n > size - done) return -1;
    done += n;
  }
  return 0;
}

static int imageRead(void *context, nxv_u64 at, void *data, nxv_u32 bytes) {
  Image *image = context;
  if (at > image->stamp.size || bytes > image->stamp.size - at) return -1;
  return transfer(image->fd, (unsigned)at, data, bytes, 0) ? -1 : (int)bytes;
}

/* The handle is retained for one synchronous operation. Check the actual path
 * at the phase boundaries, not on every in-memory FAT lookup. */
static int imageActive(void *context) { return ((Image *)context)->fd >= 0; }

static const char *imageClose(Image *image) {
  if (image->card) nxv_close(image->card);
  free(image->work);
  int failed = image->fd >= 0 && fileXioClose(image->fd) < 0;
  image->fd = -1;
  image->card = NULL;
  image->work = NULL;
  if (failed) return readError;
  // A private draft changes its timestamp as we add saves. The final
  // verification always reopens it read-only with a fresh stamp.
  return image->editing || sameImage(image->path, &image->stamp) ? NULL : changed;
}

static const char *imageOpenMode(Image *image, const char *path, int platform, int editing) {
  static nxv_u64 session;
  *image = (Image){.fd=-1, .path=path, .editing=editing};
  const char *error = lunaVmcReady(path, platform);
  if (error) return error;
  if (fileXioGetStat(path, &image->stamp) < 0 || image->stamp.hisize ||
      !FIO_S_ISREG(image->stamp.mode)) return readError;
  image->work = malloc(sizeof(*image->work));
  if (!image->work) return noMemory;
  image->fd = fileXioOpen(path, editing ? FIO_O_RDWR : FIO_O_RDONLY, 0);
  nxv_source in = {image, image->stamp.size, imageRead, imageActive, NULL};
  int status = nxv_begin(image->work, &in, ++session, &image->card);
  while (status == NXV_MORE) status = nxv_step(image->card, 8);
  if (status == NXV_OK && nxv_get_info(image->card, &image->info) == NXV_OK &&
      (image->info.image_bytes == NXV_PS1_IMAGE_BYTES) == (platform == LUNA_VMC_PS1))
    return NULL;
  imageClose(image);
  return status == NXV_IO || status == NXV_STALE ? readError : invalid;
}

static const char *imageOpen(Image *image, const char *path, int platform) {
  return imageOpenMode(image, path, platform, 0);
}

static void describeFile(SaveFile *out, const nxv_entry *in) {
  strcpy(out->name, in->name);
  out->mode = in->mode;
  out->attr = in->attributes;
  out->bytes = in->directory ? 0 : in->length;
  memcpy(out->created, in->created, 8);
  memcpy(out->modified, in->modified, 8);
}

/* Recognize actual save headers. Nonstandard or nested saves stay browse-only. */
static int describe(Image *image, const nxv_save *save, SaveEntry *entry, SaveSource *source) {
  unsigned char header[256];
  nxv_card *card = image->card;
  image->save = save->reference;
  unsigned hash = saveFingerprint(2166136261u, image->stamp.mtime, 8);
  hash = saveFingerprint(hash, &save->entry, sizeof(save->entry));
  *entry = (SaveEntry){.bytes=save->logical_bytes, .files=save->file_count};
  strcpy(entry->name, save->entry.name);
  memcpy(entry->created, save->entry.created, sizeof(entry->created));
  entry->deletable = saveDeleteName(entry->name) && saveGameFolder(entry->name) &&
                     saveDeleteAllowed(save->entry.mode);
  if (source) describeFile(&source->folder, &save->entry);
  if (image->info.image_bytes == NXV_PS1_IMAGE_BYTES) {
    if (entry->bytes < sizeof(header)) return 0;
    if (nxv_ps1_read(card, image->save, 0, header, sizeof(header)) != NXV_OK) return -1;
    if (memcmp(header, "SC", 2)) return 0;
    saveTitle(entry->title, header + 4);
    entry->copyable = saveAllowed(save->entry.mode) && entry->bytes == header[3] * NXV_PS1_BLOCK_BYTES;
    entry->deletable &= entry->copyable;
    if (source) {
      source->count = 1;
      source->files[0] = source->folder;
      source->files[0].bytes = entry->bytes;
    }
    entry->signature = saveFingerprint(hash, header, sizeof(header));
    return 1;
  }
  entry->copyable = saveAllowed(save->entry.mode) && !(save->entry.mode & 0x1000) &&
                      saveGameFolder(entry->name) && entry->files <= 128;
  int found = 0;
  unsigned cursor = 0;
  for (;;) {
    nxv_entry file;
    nxv_file_ref handle;
    int status = nxv_next_file(card, image->save, &cursor, &file, &handle);
    if (status == NXV_END) break;
    if (status == NXV_MORE) continue;
    if (status != NXV_OK) return -1;
    if (file.directory) { entry->copyable = 0; continue; }
    if (!saveAllowed(file.mode) || (file.mode & 0x1000)) entry->copyable = 0;
    if (!saveDeleteName(file.name) || !saveDeleteAllowed(file.mode)) entry->deletable = 0;
    hash = saveFingerprint(hash, &file, sizeof(file));
    if (source && source->count < 128) {
      image->rows[source->count] = cursor - 1;
      describeFile(&source->files[source->count++], &file);
    }
    if (!strcmp(file.name, "icon.sys") && file.length >= sizeof(header)) {
      unsigned got = 0;
      if (nxv_read_file(card, handle, 0, header, sizeof(header), &got) != NXV_OK ||
          got != sizeof(header)) return -1;
      if (savePs2Header(header)) {
        saveTitle(entry->title, header + 192);
        hash = saveFingerprint(hash, header, sizeof(header));
        found = 1;
      }
    }
    if (nxv_close_file(card, handle) != NXV_OK) return -1;
  }
  entry->signature = hash;
  entry->deletable &= entry->copyable;
  return found;
}

const char *saveVmcList(const SaveCard *card, SaveList *list) {
  if (!card || !list || card->port != -1) return readError;
  list->count = list->freeKB = 0;
  Image image;
  const char *error = imageOpen(&image, card->path, card->platform);
  if (error) return error;
  list->freeKB = image.info.sdk_model_free_clusters * (image.info.cluster_bytes / 1024);
  for (unsigned i = 0; i < image.info.save_count; ++i) {
    nxv_save save;
    if (nxv_get_save(image.card, i, &save) != NXV_OK) { error = readError; break; }
    int result = describe(&image, &save, &list->entries[list->count], NULL);
    if (result < 0) { error = readError; break; }
    if (result) ++list->count;
  }
  const char *closed = imageClose(&image);
  if (closed || error) list->count = 0;
  return error ? error : closed;
}

static const char *openSave(const SaveCard *card, const SaveEntry *entry,
                            SaveSource *source, int deleting) {
  if (!source || !entry || !entry->copyable || !card || card->port != -1) return changed;
  memset(source, 0, sizeof(*source));
  Image *image = malloc(sizeof(*image));
  if (!image) return noMemory;
  const char *error = imageOpen(image, card->path, card->platform);
  if (error) { free(image); return error; }
  for (unsigned i = 0; i < image->info.save_count; ++i) {
    nxv_save save;
    SaveEntry actual;
    if (nxv_get_save(image->card, i, &save) != NXV_OK) break;
    if (strcmp(save.entry.name, entry->name)) continue;
    if (describe(image, &save, &actual, source) != 1 || !actual.copyable ||
        actual.signature != entry->signature || actual.bytes != entry->bytes ||
        actual.files != entry->files || source->count != entry->files) break;
    if (deleting && (!actual.deletable || memcmp(actual.title, entry->title, sizeof(actual.title)) ||
                     memcmp(actual.created, entry->created, sizeof(actual.created)))) break;
    source->context = image;
    return NULL;
  }
  imageClose(image);
  free(image);
  return changed;
}

const char *saveVmcOpen(const SaveCard *card, const SaveEntry *entry, SaveSource *source) {
  return openSave(card, entry, source, 0);
}

const char *saveVmcRead(SaveSource *source, unsigned index, unsigned offset, void *data, unsigned bytes) {
  Image *image = source ? source->context : NULL;
  if (!image || !data || index >= source->count) return readError;
  if (image->info.image_bytes == NXV_PS1_IMAGE_BYTES)
    return nxv_ps1_read(image->card, image->save, offset, data, bytes) == NXV_OK ? NULL : readError;
  if (!image->file.session || image->current != index) {
    if (image->file.session) nxv_close_file(image->card, image->file);
    nxv_entry entry;
    unsigned cursor = image->rows[index];
    if (nxv_next_file(image->card, image->save, &cursor, &entry, &image->file) != NXV_OK ||
        entry.directory || strcmp(entry.name, source->files[index].name)) return changed;
    image->current = index;
  }
  unsigned got;
  return nxv_read_file(image->card, image->file, offset, data, bytes, &got) == NXV_OK &&
         got == bytes ? NULL : readError;
}

const char *saveVmcClose(SaveSource *source) {
  Image *image = source ? source->context : NULL;
  if (!image) return readError;
  const char *error = imageClose(image);
  free(image);
  source->context = NULL;
  return error;
}

/* Reuse the validated FAT while browsing adjacent saves. This read-only
 * handle is never used for a copy, which always reopens and rechecks both
 * cards. A session owns its path even if the caller's SaveCard is temporary. */
typedef struct {
  SaveCard card;
  Image image;
  SaveSource source;
} IconReader;

void saveIconClose(SaveIconSession *session) {
  IconReader *reader = session ? session->context : NULL;
  if (!reader) return;
  imageClose(&reader->image);
  free(reader);
  session->context = NULL;
}

static int imageIcon(IconReader *reader, const SaveEntry *entry, int copy,
                     unsigned char *data, unsigned capacity) {
  Image *image = &reader->image;
  SaveSource *source = &reader->source;
  source->count = 0;
  source->context = image;
  for (unsigned i = 0; i < image->info.save_count; ++i) {
    nxv_save save;
    SaveEntry actual;
    if (nxv_get_save(image->card, i, &save) != NXV_OK) break;
    if (strcmp(save.entry.name, entry->name)) continue;
    if (describe(image, &save, &actual, source) != 1 || actual.signature != entry->signature ||
        actual.bytes != entry->bytes || actual.files != entry->files) break;
    int bytes = saveIconData(source, reader->card.platform, copy, data, capacity, saveVmcRead);
    if (image->file.session) {
      if (nxv_close_file(image->card, image->file) != NXV_OK) bytes = 0;
      image->file = (nxv_file_ref){0};
    }
    return bytes;
  }
  return 0;
}

int saveVmcIcon(const SaveCard *card, const SaveEntry *entry, int copy,
                unsigned char *data, unsigned capacity, SaveIconSession *session) {
  if (!card || card->port != -1 || !entry || !data || !capacity) return 0;
  SaveIconSession local = {0};
  if (!session) session = &local;
  IconReader *reader = session->context;
  if (reader && (reader->card.platform != card->platform ||
                 strcmp(reader->card.path, card->path))) {
    saveIconClose(session);
    reader = NULL;
  }
  if (!reader) {
    reader = malloc(sizeof(*reader));
    if (!reader) return 0;
    reader->card = *card;
    if (imageOpen(&reader->image, reader->card.path, card->platform)) {
      free(reader);
      return 0;
    }
    session->context = reader;
  }
  int bytes = imageIcon(reader, entry, copy, data, capacity);
  if (!sameImage(reader->card.path, &reader->image.stamp)) {
    saveIconClose(session);
    return 0;
  }
  saveIconClose(&local);
  return bytes;
}

typedef struct {
  int fd, verify;
  unsigned bytes;
  unsigned char check[1024];
} Draft;

static int applyRange(void *context, nxv_u64 at, const void *data, unsigned size) {
  Draft *draft = context;
  if (size > sizeof(draft->check) || at > draft->bytes || size > draft->bytes - at) return -1;
  if (!draft->verify) return transfer(draft->fd, (unsigned)at, (void *)data, size, 1);
  return transfer(draft->fd, (unsigned)at, draft->check, size, 0) ||
         memcmp(draft->check, data, size);
}

static const char *prepare(const SaveCard *to, const char *path, SaveSource *source,
                           nxv_save_read read, const iox_stat_t *stamp) {
  /* Run the deterministic allocation twice from the original directory.
   * On pass two compare every planned write to the reopened draft, including
   * the payload reread from the source and every changed filesystem record. */
  Image image;
  for (int verify = 0; verify < 2; ++verify) {
    if (!sameImage(to->path, stamp)) return changed;
    const char *error = imageOpen(&image, to->path, to->platform);
    if (error) return error;
    Draft draft = {.verify=verify, .bytes=stamp->size};
    draft.fd = fileXioOpen(path, verify ? FIO_O_RDONLY : FIO_O_RDWR, 0);
    if (draft.fd < 0) error = "Could not open the working copy.";
    else {
      error = nxv_import(image.card, source, read, applyRange, &draft);
      if (fileXioClose(draft.fd) < 0 && !error) error = "Could not close the working copy.";
    }
    const char *closed = imageClose(&image);
    if (error || closed) return error ? error : closed;
  }
  const char *error = imageOpen(&image, path, to->platform);
  return error ? error : imageClose(&image);
}

static int writableDestination(const SaveCard *to) {
  if (!to || to->port != -1) return 0;
  const char *path = to->path;
  if (!strncmp(path, "mass", 4) && path[4] >= '0' && path[4] <= '9' && path[5] == ':')
    path += 6;
  else if (to->platform == LUNA_VMC_PS2 && !strncmp(path, "pfs0:", 5)) {
    path += 5;
    if (!strncmp(path, "/OPL/", 5)) path += 4;
  }
  else return 0;
  if (strchr(path, ':') || strchr(path, '\\') || strstr(path, "/../") ||
      strstr(path, "/./") || strstr(path, ".backup-") || strstr(path, ".luna-")) return 0;
  size_t n = strlen(path);
  for (unsigned i = 1; i < 9; ++i) {
    const char *suffix = lunaVmcRecoverySuffixes[i];
    size_t len = strlen(suffix);
    if (n >= len && !strcasecmp(path+n-len, suffix)) return 0;
  }
  if (to->platform == LUNA_VMC_PS2) return !strncasecmp(path, "/VMC/", 5);
  return to->platform == LUNA_VMC_PS1 &&
    (!strncasecmp(path, "/POPS/CARDS/", 12) || !strcasecmp(path, "/POPS/ps1emu/card0") ||
     !strcasecmp(path, "/POPS/ps1emu/card1"));
}

/* The same drive letter, size and coarse timestamp can describe another
 * card. Include all bytes, even unused blocks and unrecognized saves.
 * A private copy is checked against the original name before editing. */
static const char *targetSignature(const SaveCard *to, const char *path, unsigned bytes,
                                   unsigned *signature, LunaVmcProgress progress) {
  enum { chunk = 32768 };
  unsigned char *data = memalign(64, chunk);
  if (!data) return noMemory;
  unsigned hash = saveFingerprint(2166136261u, to->path, strlen(to->path));
  int fd = fileXioOpen(path, FIO_O_RDONLY, 0);
  const char *error = fd < 0 ? readError : NULL;
  for (unsigned at = 0; !error && at < bytes;) {
    unsigned n = bytes - at;
    if (n > chunk) n = chunk;
    int got = fileXioRead(fd, data, n);
    if (got <= 0 || (unsigned)got > n) { error = readError; break; }
    hash = saveFingerprint(hash, data, got);
    at += got;
    if (progress) progress((uint64_t)at * 100 / bytes);
  }
  if (!error && fileXioRead(fd, data, 1) != 0) error = changed;
  if (fd >= 0 && fileXioClose(fd) < 0 && !error) error = readError;
  free(data);
  if (!error) *signature = hash ? hash : 1;
  return error;
}

const char *saveVmcReady(const SaveCard *to, SaveVmcTarget *target, LunaVmcProgress progress) {
  if (!target) return changed;
  *target = (SaveVmcTarget){0};
  if (!writableDestination(to)) return "Choose a supported working memory card.";
  if (progress) progress(0);
  const char *error = lunaVmcReady(to->path, to->platform);
  if (error) return error;
  iox_stat_t stamp;
  if (fileXioGetStat(to->path, &stamp) < 0 || stamp.hisize || !FIO_S_ISREG(stamp.mode) ||
      !stamp.size || stamp.size > 64u * 1024 * 1024) return readError;
  unsigned signature;
  error = targetSignature(to, to->path, stamp.size, &signature, progress);
  if (error) return error;
  if (!sameImage(to->path, &stamp)) return changed;
  target->bytes = stamp.size;
  target->signature = signature;
  memcpy(target->mtime, stamp.mtime, sizeof(target->mtime));
  return NULL;
}

int saveVmcCanDelete(const SaveCard *card, const SaveEntry *entry) {
  // Keep deletion limited to paths that fit the original short-path tools
  // even with both maximum-width decimal suffixes.
  if (!card || !entry || !entry->copyable || !entry->deletable ||
      !saveDeleteName(entry->name) || !saveGameFolder(entry->name) ||
      strnlen(card->path, sizeof(card->path)) + sizeof(".backup-18446744073709551615-4294967295") >
          sizeof(card->path) || !writableDestination(card)) return 0;
  const char *path = card->path;
  if (strstr(path, "//") || strpbrk(path, "*?")) return 0;
  for (const char *p = path; *p; ++p)
    if (*p == '.' && (!strncasecmp(p, ".luna-", 6) || !strncasecmp(p, ".backup-", 8))) return 0;
  if (card->platform == LUNA_VMC_PS1 && !strncasecmp(path+6, "/POPS/ps1emu/", 13)) return 1;
  const char *base = strrchr(path, '/') + 1, *ext = strrchr(base, '.');
  return ext && ext != base && (!strcasecmp(ext, ".vmc") ||
      (card->platform == LUNA_VMC_PS2 && (!strcasecmp(ext, ".bin") ||
       !strcasecmp(ext, ".ps2") || !strcasecmp(ext, ".mc2"))));
}

// Directory signatures intentionally omit most payload bytes for browsing.
// Fingerprint just this save on entry into confirmation and again on commit.
const char *saveVmcDeleteReady(const SaveCard *card, SaveEntry *entry) {
  if (entry) entry->deletePayload = 0;
  if (!saveVmcCanDelete(card, entry)) return "This save cannot be deleted safely.";
  SaveSource *source = calloc(1, sizeof(*source));
  if (!source) return noMemory;
  const char *error = openSave(card, entry, source, 1);
  if (error) { free(source); return error; }
  unsigned hash = saveFingerprint(entry->signature, card->path, strlen(card->path));
  unsigned char buffer[4096] __attribute__((aligned(64)));
  for (unsigned i = 0; !error && i < source->count; ++i) {
    const SaveFile *file = &source->files[i];
    for (unsigned at = 0; at < file->bytes;) {
      unsigned n = file->bytes - at;
      if (n > sizeof(buffer)) n = sizeof(buffer);
      error = saveVmcRead(source, i, at, buffer, n);
      if (error) break;
      hash = saveFingerprint(hash, buffer, n);
      at += n;
    }
  }
  const char *closed = saveVmcClose(source);
  free(source);
  if (error || closed) return error ? error : closed;
  entry->deletePayload = hash ? hash : 1;
  return NULL;
}

static const char *checkSelection(const SaveCard *card, const SaveEntry *entry) {
  SaveEntry actual = *entry;
  const char *error = saveVmcDeleteReady(card, &actual);
  if (error) return error;
  return actual.deletePayload == entry->deletePayload ? NULL : changed;
}

/* Keep just the directory records and FAT pages emitted by nxv_delete.
 * The final comparison also checks loose files, unused blocks and saves
 * that the browser does not recognize. No complete card is held in RAM. */
typedef struct {
  unsigned at, size;
  unsigned char data[1024] __attribute__((aligned(64)));
} DeleteRange;

typedef struct {
  DeleteRange *ranges;
  unsigned count, capacity, bytes;
  int fd;
} DeleteDraft;

static int deleteRange(void *context, nxv_u64 at, const void *data, unsigned size) {
  DeleteDraft *draft = context;
  if (draft->count == draft->capacity || at >= draft->bytes || size > draft->bytes - at ||
      (draft->bytes == NXV_PS1_IMAGE_BYTES ? size != 128 : (size != 512 && size != 1024)) ||
      at % size) return -1;
  DeleteRange *range = &draft->ranges[draft->count++];
  range->at = (unsigned)at;
  range->size = size;
  memcpy(range->data, data, size);
  return transfer(draft->fd, range->at, range->data, size, 1);
}

static const char *verifyDeleteBytes(const char *original, const char *backup, const char *path,
                                    const DeleteDraft *draft) {
  enum { chunk = 32768 };
  unsigned char *buf = memalign(64, 3 * chunk);
  if (!buf) return noMemory;
  const char *paths[] = {original, backup, path};
  int fd[3] = {-1, -1, -1};
  const char *error = NULL;
  for (int i = 0; i < 3; ++i) {
    fd[i] = fileXioOpen(paths[i], FIO_O_RDONLY, 0);
    if (fd[i] < 0) { error = readError; break; }
  }
  // All supported image sizes and record alignments divide into whole chunks.
  for (unsigned at = 0; !error && at < draft->bytes; at += chunk) {
    for (int i = 0; i < 3; ++i)
      if (transfer(fd[i], at, buf + i * chunk, chunk, 0)) { error = readError; break; }
    if (error) break;
    if (memcmp(buf, buf + chunk, chunk)) { error = changed; break; }
    for (unsigned i = 0; i < draft->count; ++i) {
      const DeleteRange *range = &draft->ranges[i];
      if (range->at >= at && range->at < at + chunk)
        memcpy(buf + (range->at - at), range->data, range->size);
    }
    if (memcmp(buf, buf + 2 * chunk, chunk)) error = "The edited card failed verification.";
  }
  for (int i = 0; i < 3; ++i)
    if (fd[i] >= 0 && fileXioClose(fd[i]) < 0 && !error) error = readError;
  free(buf);
  return error;
}

static const char *checkDeleted(const char *path, int platform, const char *name,
                                unsigned before, iox_stat_t *stamp) {
  Image image;
  const char *error = imageOpen(&image, path, platform);
  if (error) return error;
  if (image.info.save_count + 1 != before) error = changed;
  for (unsigned i = 0; !error && i < image.info.save_count; ++i) {
    nxv_save save;
    if (nxv_get_save(image.card, i, &save) != NXV_OK) error = readError;
    else if (!strcmp(save.entry.name, name)) error = "The selected save is still present.";
  }
  if (stamp) *stamp = image.stamp;
  const char *closed = imageClose(&image);
  return error ? error : closed;
}

/* The save worker serializes storage calls. Adapt the two context-free
 * whole-card progress callbacks to one monotonic transaction. */
static LunaVmcProgress deleteProgress;
static void backupProgress(unsigned percent) { deleteProgress(percent * 40 / 100); }
static void draftProgress(unsigned percent) { deleteProgress(40 + percent * 40 / 100); }

const char *saveVmcDelete(const SaveCard *card, const SaveEntry *entry,
                          char backup[LUNA_VMC_PATH], LunaVmcProgress progress) {
  if (!backup) return "A backup is required to delete a save.";
  backup[0] = 0;
  if (!saveVmcCanDelete(card, entry) || !entry->deletePayload || deleteProgress) return changed;
  if (progress) progress(0);
  const char *error = checkSelection(card, entry);
  if (error) return error;
  iox_stat_t original;
  if (fileXioGetStat(card->path, &original) < 0) return readError;

  char path[LUNA_VMC_PATH];
  deleteProgress = progress;
  error = lunaVmcBackup(card->path, card->platform, path, progress ? backupProgress : NULL);
  deleteProgress = NULL;
  if (error) return error;
  strcpy(backup, path);
  if (!sameImage(card->path, &original)) return changed;
  deleteProgress = progress;
  error = lunaVmcCopyDraft(backup, card->path, path, card->platform, progress ? draftProgress : NULL);
  deleteProgress = NULL;
  if (error) return error;

  Image image;
  unsigned before = 0;
  iox_stat_t edited;
  DeleteDraft draft = {0};
  error = imageOpen(&image, backup, card->platform);
  if (!error) {
    before = image.info.save_count;
    draft.bytes = image.info.image_bytes;
    // One directory frame per PS1 block, or one PS2 row plus one
    // FAT page per 256 clusters in the worst case.
    draft.capacity = card->platform == LUNA_VMC_PS1 ? 15 : 1 + draft.bytes / (256 * 1024);
    draft.ranges = memalign(64, draft.capacity * sizeof(DeleteRange));
    if (!draft.ranges) error = noMemory;
    else if ((draft.fd = fileXioOpen(path, FIO_O_RDWR, 0)) < 0) error = "Cannot edit the working copy.";
    else {
      error = nxv_delete(image.card, entry->name, deleteRange, &draft);
      if (fileXioClose(draft.fd) < 0 && !error) error = "Could not close the working copy.";
    }
    const char *closed = imageClose(&image);
    if (!error) error = closed;
  }
  if (!error && progress) progress(85);
  if (!error) error = checkDeleted(path, card->platform, entry->name, before, &edited);
  if (!error && progress) progress(99);
  if (!error) error = verifyDeleteBytes(card->path, backup, path, &draft);
  free(draft.ranges);
  if (!error) error = checkSelection(card, entry);
  if (!error && (!sameImage(card->path, &original) || !sameImage(backup, &image.stamp) ||
                 !sameImage(path, &edited))) error = changed;
  if (!error) error = lunaVmcPublishDraft(card->path, path, card->platform);
  if (error && sameImage(card->path, &original)) lunaVmcDiscardDraft(card->path, path);
  if (!error) error = checkDeleted(card->path, card->platform, entry->name, before, NULL);
  if (!error && progress) progress(100);
  return error;
}

const char *saveVmcCopy(const SaveCard *from, const SaveEntry *entry, const SaveCard *to,
                        LunaVmcProgress progress, const SaveVmcTarget *target) {
  if (!target || !target->signature) return changed;
  if (!from || !entry || !entry->copyable || !writableDestination(to) ||
      from->platform != to->platform || (from->port < 0 && !strcasecmp(from->path, to->path)))
    return "Choose another virtual card for the same console.";
  Image check;
  const char *error = imageOpen(&check, to->path, to->platform);
  if (error) return error;
  iox_stat_t stamp = check.stamp;
  if (stamp.size != target->bytes || memcmp(stamp.mtime, target->mtime, 8)) error = changed;
  for (unsigned i = 0; !error && i < check.info.save_count; ++i) {
    nxv_save existing;
    if (nxv_get_save(check.card, i, &existing) != NXV_OK) { error = readError; break; }
    if (!strcmp(existing.entry.name, entry->name)) {
      error = "That save is already on the destination card.";
      break;
    }
  }
  const char *closed = imageClose(&check);
  if (closed || error) return error ? error : closed;

  SaveSource *source = calloc(1, sizeof(*source));
  if (!source) return noMemory;
  int physical = from->port >= 0;
  error = (physical ? savePhysicalOpen : saveVmcOpen)(from, entry, source);
  if (error) { free(source); return error; }
  char path[LUNA_VMC_PATH];
  error = lunaVmcCopyDraft(to->path, to->path, path, to->platform, progress);
  int created = !error;
  unsigned signature;
  if (!error) error = targetSignature(to, path, stamp.size, &signature, NULL);
  if (!error && signature != target->signature) error = changed;
  if (!error) error = prepare(to, path, source, physical ? savePhysicalRead : saveVmcRead, &stamp);
  closed = (physical ? savePhysicalClose : saveVmcClose)(source);
  free(source);
  if (!error) error = closed;
  if (!error && !sameImage(to->path, &stamp)) error = changed;
  /* The draft is already on the destination filesystem. Promote it by
   * rename after backing up the original, avoiding a third full-size copy. */
  char backup[LUNA_VMC_PATH];
  if (!error) error = lunaVmcBackup(to->path, to->platform, backup, progress);
  if (!error) error = targetSignature(to, to->path, stamp.size, &signature, NULL);
  if (!error && signature != target->signature) error = changed;
  if (!error && !sameImage(to->path, &stamp)) error = changed;
  if (!error) error = lunaVmcPublishDraft(to->path, path, to->platform);
  if (error && created && sameImage(to->path, &stamp)) lunaVmcDiscardDraft(to->path, path);
  return error;
}

/* A backup can replace only the freshly formatted card created for it.
 * The PS2 save count omits loose files, so also require a two-entry root. */
static const char *backupBlank(const SaveCard *blank, iox_stat_t *stamp) {
  Image image;
  const char *error = imageOpen(&image, blank->path, blank->platform);
  if (error) return error;
  int empty = !image.info.save_count;
  if (empty && blank->platform == LUNA_VMC_PS2) {
    // Superblock fields are the allocation offset, length and relative
    // root cluster. The root's "." record holds the directory row count.
    uint32_t layout[3], rows;
    empty = !transfer(image.fd, 52, layout, sizeof(layout), 0) &&
            layout[0] < image.stamp.size/1024 && layout[2] < image.stamp.size/1024 - layout[0] &&
            !transfer(image.fd, (layout[0]+layout[2])*1024+4, &rows, sizeof(rows), 0) && rows == 2;
  }
  if (stamp) *stamp = image.stamp;
  error = imageClose(&image);
  return empty ? error : "The backup requires an empty virtual card.";
}

static const char *backupAppend(const char *path, int platform, SaveSource *source, unsigned index) {
  // Rebuild the allocation map after each import. Only the private file
  // is writable, with a single descriptor for reads and incremental writes.
  Image image;
  const char *error = imageOpenMode(&image, path, platform, 1);
  if (error) return error;
  Draft draft = {.fd=image.fd, .bytes=image.stamp.size};
  if (image.info.save_count != index) error = changed;
  else error = nxv_import(image.card, source, savePhysicalRead, applyRange, &draft);
  const char *closed = imageClose(&image);
  return error ? error : closed;
}

static int backupMetadata(const SaveFile *a, const SaveFile *b) {
  return (a->mode | 0x8000u) == b->mode && a->attr == b->attr &&
         !memcmp(a->created, b->created, 8) && !memcmp(a->modified, b->modified, 8);
}

static const char *backupVerify(Image *image, unsigned index, SaveSource *source, SaveSource *copy,
                                SaveEntry *verified) {
  const char *failed = "Could not verify the memory card backup.";
  int ps2 = image->info.image_bytes != NXV_PS1_IMAGE_BYTES;
  nxv_save save;
  SaveEntry entry;
  memset(copy, 0, sizeof(*copy));
  if (nxv_get_save(image->card, index, &save) != NXV_OK ||
      describe(image, &save, &entry, copy) != 1 || !entry.copyable ||
      strcmp(source->folder.name, copy->folder.name) || source->count != copy->count ||
      (ps2 && !backupMetadata(&source->folder, &copy->folder))) return failed;
  copy->context = image;
  unsigned char expected[1024], actual[1024];
  for (unsigned i = 0; i < source->count; ++i) {
    const SaveFile *a = &source->files[i], *b = &copy->files[i];
    if (strcmp(a->name, b->name) || a->bytes != b->bytes ||
        (ps2 && !backupMetadata(a, b))) return failed;
    for (unsigned at = 0; at < a->bytes; at += sizeof(actual)) {
      unsigned bytes = a->bytes - at;
      if (bytes > sizeof(actual)) bytes = sizeof(actual);
      const char *error = savePhysicalRead(source, i, at, expected, bytes);
      if (error) return error;
      if (saveVmcRead(copy, i, at, actual, bytes) || memcmp(expected, actual, bytes)) return failed;
    }
  }
  if (image->file.session && nxv_close_file(image->card, image->file) != NXV_OK) return failed;
  image->file = (nxv_file_ref){0};
  if (verified) *verified = entry;
  return NULL;
}

/* Physical deletion needs the selected save, including its exact payload, on
 * an ordinary browsable VMC. Verify the draft and the published image against
 * separate fresh reads of the physical card. Only the latter yields the entry
 * the physical writer can reopen to stage a restore before deleting anything. */
const char *savePhysicalDeleteBackup(const SaveCard *physical, const SaveEntry *entry,
                                     const SaveCard *blank, LunaVmcProgress progress,
                                     SaveEntry *archived) {
  if (!archived || archived == entry) return "The backup selection is invalid.";
  *archived = (SaveEntry){0};
  if (!physical || physical->port < 0 || physical->port > 1 ||
      !saveVmcCanDelete(blank, entry) || physical->platform != blank->platform ||
      (blank->platform == LUNA_VMC_PS1 && strncasecmp(blank->path+6, "/POPS/CARDS/", 12)))
    return "Choose a new virtual card for the same console.";

  iox_stat_t original, verified;
  const char *error = backupBlank(blank, &original);
  if (error) return error;
  SaveSource *source = calloc(2, sizeof(*source));
  if (!source) return noMemory;
  char path[LUNA_VMC_PATH];
  if (progress) progress(0);
  error = lunaVmcCopyDraft(blank->path, blank->path, path, blank->platform, NULL);
  int created = !error;
  SaveEntry result = {0};
  for (int pass = 0; !error && pass < 3; ++pass) {
    if (progress) progress(20 * (pass + 1));
    error = savePhysicalOpen(physical, entry, source);
    if (error) break;
    if (!pass) error = backupAppend(path, blank->platform, source, 0);
    else {
      Image image;
      error = imageOpen(&image, pass == 1 ? path : blank->path, blank->platform);
      if (!error) {
        if (image.info.save_count != 1) error = "The backup must contain only the selected save.";
        else error = backupVerify(&image, 0, source, source+1, &result);
        if (!error && (!result.deletable || result.bytes != entry->bytes ||
                       result.files != entry->files || strcmp(result.name, entry->name)))
          error = "The selected save could not be verified for restoration.";
        verified = image.stamp;
        const char *closed = imageClose(&image);
        if (!error) error = closed;
      }
    }
    const char *closed = savePhysicalClose(source);
    if (!error) error = closed;
    if (!error && pass == 1) {
      error = backupBlank(blank, NULL);
      if (!error && (!sameImage(blank->path, &original) || !sameImage(path, &verified)))
        error = changed;
      if (!error) {
        error = lunaVmcPublishDraft(blank->path, path, blank->platform);
        if (!error) created = 0;
      }
    }
  }
  free(source);
  if (created && sameImage(blank->path, &original)) lunaVmcDiscardDraft(blank->path, path);
  if (error) return error;
  if (!sameImage(blank->path, &verified)) return changed;
  *archived = result;
  if (progress) progress(70);
  return NULL;
}

const char *savePhysicalBackup(const SaveCard *physical, const SaveCard *blank,
                               LunaVmcProgress progress, const SaveTargetCheck *check) {
  if (!physical || physical->port < 0 || physical->port > 1 || !check ||
      !writableDestination(blank) || physical->platform != blank->platform)
    return "Choose an empty virtual card for the same console.";
  const char *error = savePhysicalUnchanged(physical, check);
  iox_stat_t original;
  if (!error) error = backupBlank(blank, &original);
  if (error) return error;
  SaveList *list = calloc(1, sizeof(*list));
  SaveSource *source = calloc(2, sizeof(*source));
  if (!list || !source) error = noMemory;
  if (!error) error = savePhysicalList(physical, list);
  unsigned count = 0;
  if (!error) {
    for (unsigned i = 0; i < list->count; ++i)
      if (list->entries[i].copyable) list->entries[count++] = list->entries[i];
    if (!count) error = "There are no copyable saves to back up.";
  }
  char path[LUNA_VMC_PATH];
  if (!error) error = lunaVmcCopyDraft(blank->path, blank->path, path, blank->platform, NULL);
  int created = !error;
  Image final;
  for (int verify = 0; !error && verify < 2; ++verify) {
    if (verify) {
      error = imageOpen(&final, path, blank->platform);
      if (error) break;
      if (final.info.save_count != count) error = changed;
    }
    for (unsigned i = 0; !error && i < count; ++i) {
      if (progress) progress(50*verify + i*50/count);
      error = savePhysicalUnchanged(physical, check);
      if (!error) error = savePhysicalOpen(physical, &list->entries[i], source);
      if (error) break;
      error = verify ? backupVerify(&final, i, source, source+1, NULL)
                     : backupAppend(path, blank->platform, source, i);
      const char *closed = savePhysicalClose(source);
      if (!error) error = closed;
    }
    if (verify) {
      const char *closed = imageClose(&final);
      if (!error) error = closed;
    }
  }
  free(source);
  free(list);
  if (!error) error = backupBlank(blank, NULL);
  if (!error) error = savePhysicalUnchanged(physical, check);
  if (!error && (!sameImage(blank->path, &original) || !sameImage(path, &final.stamp))) error = changed;
  if (!error) error = lunaVmcPublishDraft(blank->path, path, blank->platform);
  if (error && created && sameImage(blank->path, &original)) lunaVmcDiscardDraft(blank->path, path);
  if (!error && progress) progress(100);
  return error;
}
