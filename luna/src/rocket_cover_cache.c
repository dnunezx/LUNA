#include "rocket_cover_cache.h"
#include <fcntl.h>
#include <limits.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#ifdef __PS2__
#include <libmc.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#endif

#define MAX_PNG_BYTES (3 * 1024 * 1024)
#define MAX_PNG_DIMENSION 2048
#define PNG_WORK_BYTES (8 * 1024 * 1024)
#define IO_CHUNK_BYTES 8192

static int renameFile(const char *from, const char *to) {
  if (!rename(from, to)) return 0;
#ifdef __PS2__
  // The ROM memory-card driver may only implement rename via libmc.
  if (!strncmp(from, "mc", 2) && (from[2] == '0' || from[2] == '1') && from[3] == ':') {
    int result;
    return mcInit(MC_TYPE_MC) >= 0 &&
           mcRename(from[2] - '0', 0, from + 4, strrchr(to, '/') + 1) >= 0 &&
           mcSync(MC_WAIT, NULL, &result) == 1 && result == 0 ? 0 : -1;
  }
#endif
  return -1;
}

static int syncVolume(const char *path) {
#ifdef __PS2__
  if (!strncmp(path, "pfs0:", 5)) return fileXioSync("pfs0:", FXIO_WAIT) < 0 ? -1 : 0;
#else
  (void)path;
#endif
  return 0;
}

int rocketPublishFile(const char *stage, const char *primary, const char *backup, int keepBackup) {
  struct stat status;
  if (syncVolume(stage)) return -1;
  if (!stat(primary, &status)) {
    if (!S_ISREG(status.st_mode)) return -1;
    if (keepBackup) {
      if (remove(primary)) return -1;
    } else {
      // Preserve the primary before publishing on filesystems such as FAT
      // that cannot rename over an existing file. The backup remains readable
      // if power is lost or promotion fails.
      remove(backup);
      if (renameFile(primary, backup) || syncVolume(backup)) return -1;
    }
  }
  if (renameFile(stage, primary)) return -1;
  return syncVolume(primary);
}

static int readExact(int fd, void *buffer, size_t bytes, const volatile int *cancelled) {
  uint8_t *out = buffer;
  while (bytes && !*cancelled) {
    size_t chunk = bytes < IO_CHUNK_BYTES ? bytes : IO_CHUNK_BYTES;
    ssize_t amount = read(fd, out, chunk);
    if (amount <= 0) return -1;
    bytes -= amount;
    out += amount;
  }
  return bytes ? -1 : 0;
}

static int writeExact(int fd, const void *buffer, size_t bytes, const volatile int *cancelled) {
  const uint8_t *in = buffer;
  while (bytes && !*cancelled) {
    size_t chunk = bytes < IO_CHUNK_BYTES ? bytes : IO_CHUNK_BYTES;
    ssize_t amount = write(fd, in, chunk);
    if (amount <= 0) return -1;
    bytes -= amount;
    in += amount;
  }
  return bytes ? -1 : 0;
}

static int readCache(const char *path, const RocketCoverCacheHeader *expected,
                     RocketCoverCacheHeader *header, const volatile int *cancelled) {
  if (*cancelled) return 0;
  int fd = open(path, O_RDONLY);
  if (fd < 0) return 0;
  int valid = !readExact(fd, header, sizeof(*header), cancelled) &&
      header->magic == expected->magic && header->version == expected->version &&
      header->headerBytes == sizeof(*header) &&
      !memcmp(header->titleId, expected->titleId, sizeof(header->titleId)) &&
      header->width == expected->width && header->height == expected->height &&
      header->pixelFormat == expected->pixelFormat && header->payloadBytes == expected->payloadBytes;
  if (valid) {
    uint8_t buffer[2048];
    uint32_t crc = 0;
    for (size_t left = header->payloadBytes; left;) {
      size_t count = left < sizeof(buffer) ? left : sizeof(buffer);
      if (readExact(fd, buffer, count, cancelled)) {
        valid = 0;
        break;
      }
      crc = crc32(crc, buffer, count);
      left -= count;
    }
    valid = valid && crc == header->payloadCrc && read(fd, buffer, 1) == 0;
  }
  // Some PS2 storage drivers return a positive completion status.
  return close(fd) >= 0 && valid;
}

static uint8_t *readSource(const char *path, RocketCoverCacheHeader *header,
                           const volatile int *cancelled) {
  if (*cancelled) return NULL;
  int fd = open(path, O_RDONLY);
  if (fd < 0) return NULL;
  off_t length = lseek(fd, 0, SEEK_END);
  uint8_t *data = length >= 8 && length <= MAX_PNG_BYTES && lseek(fd, 0, SEEK_SET) == 0 ?
      malloc(length) : NULL;
  if (data) {
    uint32_t crc = 0;
    size_t offset = 0;
    while (offset < (size_t)length) {
      size_t count = (size_t)length - offset;
      if (count > IO_CHUNK_BYTES) count = IO_CHUNK_BYTES;
      if (readExact(fd, data + offset, count, cancelled)) break;
      crc = crc32(crc, data + offset, count);
      offset += count;
    }
    uint8_t extra;
    if (offset == (size_t)length && read(fd, &extra, 1) == 0) {
      header->sourceBytes = length;
      header->sourceCrc = crc;
    }
  }
  if (close(fd) < 0 || !header->sourceBytes) {
    free(data);
    return NULL;
  }
  return data;
}

typedef struct {
  const uint8_t *data;
  size_t remaining;
  const volatile int *cancelled;
  uint8_t *rows;
} CoverPng;

static void readPng(png_structp png, png_bytep output, png_size_t size) {
  CoverPng *input = png_get_io_ptr(png);
  if (*input->cancelled || size > input->remaining) png_error(png, "Incomplete cover");
  memcpy(output, input->data, size);
  input->data += size;
  input->remaining -= size;
}

static void pngFailed(png_structp png, png_const_charp message) {
  (void)message;
  png_longjmp(png, 1);
}

static void pngWarning(png_structp png, png_const_charp message) {
  (void)png;
  (void)message;
}

// Match ROCKET's integer area filter and scale alpha after averaging. Ordinary
// PNGs need only the last source row, which may straddle two output rows.
static void resizeCover(png_structp png, const CoverPng *input, int interlaced,
                        unsigned width, unsigned height, uint8_t *output) {
  const unsigned outWidth = ROCKET_COVER_CACHE_WIDTH;
  const unsigned outHeight = ROCKET_COVER_CACHE_HEIGHT;
  const unsigned area = width * height;
  unsigned nextRow = 0;
  for (unsigned y = 0; y < outHeight; y++) {
    if (*input->cancelled) png_error(png, "Cancelled cover");
    unsigned sums[ROCKET_COVER_CACHE_WIDTH][4] = {{0}};
    unsigned top = y * height, bottom = top + height;
    for (unsigned row = top / outHeight; row * outHeight < bottom; row++) {
      const uint8_t *source = input->rows;
      if (interlaced) {
        source += row * width * 4;
      } else if (row == nextRow) {
        png_read_row(png, input->rows, NULL);
        nextRow++;
      }
      unsigned rowTop = row * outHeight, rowBottom = rowTop + outHeight;
      unsigned vertical = (bottom < rowBottom ? bottom : rowBottom) -
                          (top > rowTop ? top : rowTop);
      for (unsigned x = 0; x < outWidth; x++) {
        unsigned left = x * width, right = left + width;
        for (unsigned column = left / outWidth; column * outWidth < right; column++) {
          unsigned columnLeft = column * outWidth, columnRight = columnLeft + outWidth;
          unsigned horizontal = (right < columnRight ? right : columnRight) -
                                (left > columnLeft ? left : columnLeft);
          unsigned weight = horizontal * vertical;
          for (unsigned channel = 0; channel < 4; channel++)
            sums[x][channel] += source[column * 4 + channel] * weight;
        }
      }
    }
    for (unsigned x = 0; x < outWidth; x++) {
      for (unsigned channel = 0; channel < 3; channel++)
        *output++ = (sums[x][channel] + area / 2) / area;
      unsigned alpha = (sums[x][3] + area / 2) / area;
      *output++ = (alpha * 128 + 127) / 255;
    }
  }
}

static int decodeCover(CoverPng *input, uint8_t *output) {
  if (png_sig_cmp(input->data, 0, 8)) return -1;
  png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, pngFailed, pngWarning);
  if (!png) return -1;
  png_infop info = png_create_info_struct(png);
  if (!info || setjmp(png_jmpbuf(png))) {
    png_destroy_read_struct(&png, &info, NULL);
    return -1;
  }
  png_set_read_fn(png, input, readPng);
  png_set_user_limits(png, MAX_PNG_DIMENSION, MAX_PNG_DIMENSION);
  png_set_chunk_cache_max(png, 16);
  png_set_chunk_malloc_max(png, 128 * 1024);
  png_set_keep_unknown_chunks(png, PNG_HANDLE_CHUNK_NEVER, NULL, 0);
  png_read_info(png, info);

  unsigned width = png_get_image_width(png, info), height = png_get_image_height(png, info);
  int color = png_get_color_type(png, info), depth = png_get_bit_depth(png, info);
  if (depth == 16) png_set_strip_16(png);
  if (color == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
  if (color == PNG_COLOR_TYPE_GRAY && depth < 8) png_set_expand_gray_1_2_4_to_8(png);
  if (color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png);
  if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
  else if (!(color & PNG_COLOR_MASK_ALPHA)) png_set_filler(png, 255, PNG_FILLER_AFTER);
  int passes = png_set_interlace_handling(png);
  png_read_update_info(png, info);

  size_t stride = png_get_rowbytes(png, info);
  size_t bytes = stride * (passes > 1 ? height : 1);
  if (stride != width * 4 || bytes > PNG_WORK_BYTES - input->remaining ||
      !(input->rows = calloc(1, bytes))) png_error(png, "Cover workspace");
  if (passes > 1) {
    for (int pass = 0; pass < passes; pass++) {
      for (unsigned row = 0; row < height; row++) {
        if (*input->cancelled) png_error(png, "Cancelled cover");
        png_read_row(png, input->rows + stride * row, NULL);
      }
    }
  }
  resizeCover(png, input, passes > 1, width, height, output);
  png_read_end(png, NULL);
  png_destroy_read_struct(&png, &info, NULL);
  return 0;
}

static int ensureDirectory(const char *path) {
  struct stat status;
  return !mkdir(path, 0777) || (!stat(path, &status) && S_ISDIR(status.st_mode));
}

static int buildPath(char *path, const char *volume, const char *suffix) {
  int length = snprintf(path, PATH_MAX + 1, "%s/ROCKET%s", volume, suffix);
  return length >= 0 && length <= PATH_MAX;
}

int rocketCacheCover(const char *volume, const char *sourcePath, const char *titleId,
                     const volatile int *cancelled) {
  if (*cancelled || !*titleId || strlen(titleId) >= sizeof(((RocketCoverCacheHeader *)0)->titleId) ||
      titleId[strspn(titleId, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-.")])
    return 0;
  char suffix[48], primary[PATH_MAX + 1], backup[PATH_MAX + 1], stage[PATH_MAX + 1];
  snprintf(suffix, sizeof(suffix), "/CACHE/%s.RCT", titleId);
  if (!buildPath(primary, volume, suffix)) return 0;
  snprintf(suffix, sizeof(suffix), "/CACHE/%s.BAK", titleId);
  if (!buildPath(backup, volume, suffix)) return 0;

  RocketCoverCacheHeader header = {
    .magic = ROCKET_COVER_CACHE_MAGIC, .version = ROCKET_COVER_CACHE_VERSION,
    .headerBytes = sizeof(header), .width = ROCKET_COVER_CACHE_WIDTH,
    .height = ROCKET_COVER_CACHE_HEIGHT, .pixelFormat = ROCKET_COVER_CACHE_RGBA8888_GS,
    .payloadBytes = ROCKET_COVER_CACHE_BYTES
  };
  strcpy(header.titleId, titleId);
  uint8_t *source = readSource(sourcePath, &header, cancelled);
  RocketCoverCacheHeader existing;
  int primaryValid = readCache(primary, &header, &existing, cancelled);
  int keepBackup = !primaryValid && !*cancelled && readCache(backup, &header, &existing, cancelled);
  int available = primaryValid || keepBackup;
  if (*cancelled || !source || (available && existing.sourceBytes == header.sourceBytes &&
                               existing.sourceCrc == header.sourceCrc)) {
    free(source);
    return available;
  }

  uint8_t *pixels = malloc(ROCKET_COVER_CACHE_BYTES);
  CoverPng png = {source, header.sourceBytes, cancelled, NULL};
  int decoded = pixels && !decodeCover(&png, pixels);
  free(png.rows);
  free(source);
  if (!decoded || *cancelled || !buildPath(stage, volume, "") || !ensureDirectory(stage) ||
      !buildPath(stage, volume, "/CACHE") || !ensureDirectory(stage)) goto done;
  snprintf(suffix, sizeof(suffix), "/CACHE/%s.TMP", titleId);
  if (!buildPath(stage, volume, suffix)) goto done;
  header.payloadCrc = crc32(0, pixels, ROCKET_COVER_CACHE_BYTES);
  int fd = open(stage, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd < 0) goto done;
  int written = !writeExact(fd, &header, sizeof(header), cancelled) &&
                !writeExact(fd, pixels, ROCKET_COVER_CACHE_BYTES, cancelled);
  if (close(fd) >= 0 && written && !*cancelled && readCache(stage, &header, &existing, cancelled) &&
      !memcmp(&header, &existing, sizeof(header)) && !*cancelled &&
      !rocketPublishFile(stage, primary, backup, keepBackup))
    available = 1;
  remove(stage);
done:
  free(pixels);
  return available;
}
