// Original LUNA code: Danny Nunez (dnunezx) 2026
#include "core_paths.h"
#include "common.h"
#include "luna_psxcore.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

static char launcher[PATH_MAX + 1];
static char entries[LUNA_CORE_COUNT][PATH_MAX + 1];

// The complete boot set must include each distinct launch slot.
_Static_assert(LUNA_CORE_COUNT == 3 &&
               ((1u << LUNA_CORE_NEUTRINO) | (1u << LUNA_CORE_OPL) |
                (1u << LUNA_CORE_PSXCORE)) == (1u << LUNA_CORE_COUNT) - 1u,
               "Incomplete frontend core set");

#ifndef LUNA_EMULATOR_BUILD
#include "luna_core_layout.h"
#else
static const char *const paths[LUNA_CORE_COUNT] = {
    [LUNA_CORE_NEUTRINO] = "CORES/NEUTRINO/neutrino.elf",
    [LUNA_CORE_OPL] = "CORES/OPL/ee_core.elf",
    [LUNA_CORE_PSXCORE] = "CORES/PSXCORE/psxcore-runtime-bootstrap.elf",
};
static const char *const hostPaths[LUNA_CORE_COUNT] = {
    [LUNA_CORE_NEUTRINO] = "neutrino.elf",
    [LUNA_CORE_OPL] = "opl/ee_core.elf",
    [LUNA_CORE_PSXCORE] = "psxcore-runtime-bootstrap.elf",
};
#endif

static const char *configure(const char *directory, size_t length) {
  const char *const *names = paths;
#ifdef LUNA_EMULATOR_BUILD
  // The portable direct-ELF build keeps its payloads at the HostFS root.
  if (!length || !strchr(directory, ':') ||
      (length == 5 && !strncmp(directory, "host:", 5)) ||
      (length == 6 && !strncmp(directory, "host:/", 6))) {
    directory = "host:/";
    length = 6;
    names = hostPaths;
  }
#endif
  if (!length || length + (directory[length - 1] != '/') >= sizeof(launcher)) goto invalid;
  memmove(launcher, directory, length);
  if (launcher[length - 1] != '/') launcher[length++] = '/';
  launcher[length] = '\0';
  for (int i = 0; i < LUNA_CORE_COUNT; ++i) {
    int n = snprintf(entries[i], sizeof(entries[i]), "%s%s", launcher, names[i]);
    if (n < 0 || (size_t)n >= sizeof(entries[i])) goto invalid;
  }
  return NULL;

invalid:
  launcher[0] = '\0';
  memset(entries, 0, sizeof(entries));
  return LUNA_INSTALL_ERROR;
}

const char *lunaCoresConfigure(const char *directory) {
  return configure(directory, directory ? strlen(directory) : 0);
}

const char *lunaCoresConfigureBoot(const char *bootPath, const char *cwd) {
  const char *device = bootPath ? strchr(bootPath, ':') : NULL;
  if (device && device != bootPath && *bootPath != '-' && device[1] == '/') {
    const char *slash = strrchr(device, '/');
    return configure(bootPath, (size_t)(slash + 1 - bootPath));
  }
  return lunaCoresConfigure(cwd);
}

const char *lunaLauncherDirectory(void) { return launcher; }
const char *lunaCoreEntryPath(LunaCore core) {
  return (unsigned)core < LUNA_CORE_COUNT ? entries[core] : NULL;
}

int lunaCorePath(char *out, size_t capacity, LunaCore core, const char *filename) {
  if (!out || !capacity || (unsigned)core >= LUNA_CORE_COUNT || !filename || !*filename)
    return -EINVAL;
  const char *path = entries[core];
  const char *slash = strrchr(path, '/');
  if (!slash) return -ENOENT;
  int length = snprintf(out, capacity, "%.*s%s", (int)(slash + 1 - path), path, filename);
  return length < 0 || (size_t)length >= capacity ? -ENAMETOOLONG : 0;
}
