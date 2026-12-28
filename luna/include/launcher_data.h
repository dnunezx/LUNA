// Original LUNA code: Danny Nunez (dnunezx) 2026
#ifndef LUNA_LAUNCHER_DATA_H
#define LUNA_LAUNCHER_DATA_H

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

// Only launcher-owned settings in the FMCB installation use DATA. Keep
// each old record and its recovery file together, without moving either.
static inline const char *launcherDataPrefix(const char *directory, const char *name,
                                             const char *recovery) {
  if (strncmp(directory, "mc", 2) || (directory[2] != '0' && directory[2] != '1') ||
      (strcmp(directory + 3, ":/APP_LUNA") && strcmp(directory + 3, ":/APP_LUNA/"))) return "";
  const char *separator = directory[strlen(directory) - 1] == '/' ? "" : "/";
  const char *suffixes[] = {"", recovery};
  for (int i = 0; i < 2; i++) {
    char path[64];
    int length = snprintf(path, sizeof(path), "%s%s%s%s", directory, separator, name, suffixes[i]);
    if (length < 0 || (size_t)length >= sizeof(path)) return NULL;
    FILE *file = fopen(path, "rb");
    if (file) {
      fclose(file);
      return "";
    }
    // A failed read must not silently redirect writes to a second record.
    if (errno != ENOENT) return NULL;
  }
  return "DATA/";
}

// Create the directory only on the first save. Reading settings must never
// write to the card, including when starting a game through ROCKET.
static inline int prepareLauncherData(const char *path) {
  char directory[] = "mc0:/APP_LUNA/DATA";
  if (strncmp(path, "mc", 2) || (path[2] != '0' && path[2] != '1') ||
      strncmp(path + 3, ":/APP_LUNA/DATA/", sizeof(":/APP_LUNA/DATA/") - 1)) return 0;
  directory[2] = path[2];
  struct stat status;
  if (!stat(directory, &status)) return S_ISDIR(status.st_mode) ? 0 : -EIO;
  return errno == ENOENT && !mkdir(directory, 0777) ? 0 : -EIO;
}

#endif
