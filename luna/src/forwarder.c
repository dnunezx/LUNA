#include "common.h"
#include "core_paths.h"
#include "forwarder.h"
#include "devices/devices.h"
#include "neutrino.h"
#include "devices/init.h"
#include "options.h"
#include "storage.h"
#include "devices/title_id.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

int forwardBoot(const char *bootPath, const char **problem) {
  int res;
  *problem = NULL;
  if (!LAUNCHER_OPTIONS.noInit)
    res = initModules(LAUNCHER_OPTIONS.mode);
  else
    res = initModules(MODE_NONE);
  if (res) {
    return res;
  }

  char cwd[PATH_MAX + 1];
  const char *directory = getcwd(cwd, sizeof(cwd));
  storageConfigure(directory, LAUNCHER_OPTIONS.mode & STORAGE_SUPPORTED, MODE_NONE, 0);
  res = storageConfigError();
  if (res) return res;

  int deviceCount = initDeviceMap();
  if (deviceCount <= 0) {
    return -ENODEV;
  }

  *problem = lunaCoresConfigureBoot(bootPath, directory);
  if (*problem || tryFile(LAUNCHER_OPTIONS.image) < 0) {
    return -ENOENT;
  }

  Target target = {
      .idx = 0,
      .id = getTitleID(LAUNCHER_OPTIONS.image),
      .fullPath = LAUNCHER_OPTIONS.image,
  };

  char *fileext = strrchr(LAUNCHER_OPTIONS.image, '.');
  if (fileext && !strcasecmp(fileext, ".iso")) {
    // Get file name without the extension
    char *isoName = strrchr(LAUNCHER_OPTIONS.image, '/');
    if (!isoName)
      isoName = LAUNCHER_OPTIONS.image;
    else
      isoName++;

    int nameLength = (int)(fileext - isoName);
    target.name = calloc(sizeof(char), nameLength + 1);
    if (!target.name) {
      free(target.id);
      return -ENOMEM;
    }
    strncpy(target.name, isoName, nameLength);
  }

  for (int i = 0; i < deviceCount; i++)
    if (strstr(LAUNCHER_OPTIONS.image, deviceModeMap[i].mountpoint)) {
      target.device = &deviceModeMap[i];
      break;
    }

  if (!target.device || !target.name) {
    res = target.device ? -EINVAL : -ENODEV;
  } else {
    ArgumentList *arguments = loadLaunchArgumentLists(&target);
    if (!arguments) {
      res = -EBADMSG;
    } else {
      launchTitle(&target, arguments);
      freeArgumentList(arguments);
      res = -ENOENT;
    }
  }
  free(target.name);
  free(target.id);
  return res;
}
