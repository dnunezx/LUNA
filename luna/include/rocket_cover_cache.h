#ifndef LUNA_ROCKET_COVER_CACHE_H
#define LUNA_ROCKET_COVER_CACHE_H

#include <stdint.h>

#define ROCKET_COVER_CACHE_MAGIC 0x564f4352u /* RCOV */
#define ROCKET_COVER_CACHE_VERSION 2
#define ROCKET_COVER_CACHE_WIDTH 128
#define ROCKET_COVER_CACHE_HEIGHT 160
#define ROCKET_COVER_CACHE_RGBA8888_GS 1
#define ROCKET_COVER_CACHE_BYTES (ROCKET_COVER_CACHE_WIDTH * ROCKET_COVER_CACHE_HEIGHT * 4)

// Little-endian on disk, followed immediately by the tightly packed RGBA payload.
// Checksums are standard CRC-32 (zlib). Source CRC covers the entire PNG file.
typedef struct {
  uint32_t magic;
  uint16_t version;
  uint16_t headerBytes;
  char titleId[16];
  uint16_t width;
  uint16_t height;
  uint32_t pixelFormat;
  uint32_t payloadBytes;
  uint32_t payloadCrc;
  uint32_t sourceBytes;
  uint32_t sourceCrc;
} RocketCoverCacheHeader;

_Static_assert(sizeof(RocketCoverCacheHeader) == 48, "ROCKET cover cache header size");
_Static_assert(ROCKET_COVER_CACHE_BYTES == 81920, "ROCKET cover cache payload size");

// Call on the background worker. The source and output are on the same volume.
// Returns 1 when ROCKET has a usable primary or backup entry, even if an older
// texture had to be retained. Returns 0 when the title has no usable entry.
int rocketCacheCover(const char *volume, const char *sourcePath, const char *titleId,
                     const volatile int *cancelled);

// Publish a verified stage on storage that may lack overwrite-rename. Readers
// must try the backup if the primary file is missing or invalid.
int rocketPublishFile(const char *stage, const char *primary, const char *backup, int keepBackup);

#endif
