// LUNA 2026
#include "options.h"
#include "cheat_storage.h"
#include "common.h"
#include "devices/devices.h"
#include "ui/game_options.h"
#include "storage.h"
#include "vmc_storage.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libcdvd.h>
#include <ps2sdkapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>

static int parseOptionsFile(ArgumentList *result, FILE *file, struct DeviceMapEntry *device);

const char BASE_CONFIG_PATH[] = "/LUNA";
const size_t BASE_CONFIG_PATH_LEN = sizeof(BASE_CONFIG_PATH) / sizeof(char);

const char globalOptionsPath[] = "/global.yaml";
const char lastTitlePath[] = "/lastTitle.bin";
static const char lastTitleTempPath[] = "/lastTitle.bin.tmp";
static const char ps2LogoPath[] = "/ps2Logo.txt";
static const char ps2LogoTempPath[] = "/ps2Logo.txt.tmp";
static const char gameCorePath[] = "/gameCore.txt";
static const char gameCoreTempPath[] = "/gameCore.txt.tmp";

// A NULL filename returns the configuration directory.
int buildConfigFilePath(char *targetPath, size_t targetSize, const char *targetMountpoint,
                        const char *targetFileName) {
  int length = snprintf(targetPath, targetSize, "%s%s%s%s", targetMountpoint, BASE_CONFIG_PATH,
                        (targetFileName != NULL && targetFileName[0] != '/') ? "/" : "",
                        targetFileName != NULL ? targetFileName : "");
  if (length < 0 || (size_t)length >= targetSize) {
    if (targetSize > 0)
      targetPath[0] = '\0';
    return -ENAMETOOLONG;
  }
  return 0;
}

static int mmcePathMissing(const char *path) {
  const char *name = strrchr(path, '/');
  if (!name || !name[1])
    return 0;
  char parent[PATH_MAX];
  size_t length = (size_t)(name - path);
  int atRoot = length && name[-1] == ':';
  if (length + atRoot >= sizeof(parent))
    return 0;
  memcpy(parent, path, length);
  // The raw fileXio call needs a slash to address the MMCE root directory.
  if (atRoot) parent[length++] = '/';
  parent[length] = '\0';

  int directory = fileXioDopen(parent);
  if (directory < 0)
    return !atRoot && (directory == -ENOENT || (directory == -1 && mmcePathMissing(parent)));
  iox_dirent_t entry;
  int result;
  while ((result = fileXioDread(directory, &entry)) > 0) {
    if (!strcasecmp(entry.name, name + 1))
      break;
  }
  return fileXioDclose(directory) >= 0 && result == 0;
}

int configFileMissing(const char *path) {
  iox_stat_t info;
  // BDM exposes raw FatFs errors. PS2SDK's stat wrapper can also obscure the
  // UDPFS server's distinction between a missing file and a storage error.
  if (!strncmp(path, "mass", 4) && path[4] >= '0' && path[4] <= '9' && path[5] == ':') {
    int result = fileXioGetStat(path, &info);
    return result == -4 || result == -5;
  }
  if (!strncmp(path, "udpfs0:", 7))
    return fileXioGetStat(path, &info) == -ENOENT;
  if (!strncmp(path, "mmce0:", 6) || !strncmp(path, "mmce1:", 6)) {
    int result = fileXioGetStat(path, &info);
    // MMCE can return the same -1 for a missing file and a device error.
    // Require a complete directory listing before treating the path as absent.
    return result == -ENOENT || (result == -1 && mmcePathMissing(path));
  }
  struct stat posixInfo;
  return stat(path, &posixInfo) < 0 && errno == ENOENT;
}

static int readAll(int fd, void *buffer, size_t length) {
  size_t offset = 0;
  while (offset < length) {
    int result = read(fd, (char *)buffer + offset, length - offset);
    if (result <= 0)
      return -EIO;
    offset += (size_t)result;
  }
  return 0;
}

static int writeAll(int fd, const void *buffer, size_t length) {
  size_t offset = 0;
  while (offset < length) {
    int result = write(fd, (const char *)buffer + offset, length - offset);
    if (result <= 0)
      return -EIO;
    offset += (size_t)result;
  }
  return 0;
}

int commitConfigFileBuffered(const char *tempPath, const char *path, void *buffer, size_t capacity) {
  if (!buffer || !capacity || !strcmp(tempPath, path))
    return -EINVAL;
  // Keep the complete staged record until the destination is closed. On the
  // ATA filesystem, remove/rename has left neither file available after a
  // failed commit. Readers accept the temporary record if a copy is interrupted.
  int source = open(tempPath, O_RDONLY);
  if (source < 0) {
    return -EIO;
  }
  int destination = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (destination < 0) {
    close(source);
    return -EIO;
  }
  int result = 0;
  ssize_t count;
  while ((count = read(source, buffer, capacity)) > 0) {
    if (writeAll(destination, buffer, (size_t)count)) {
      result = -EIO;
      break;
    }
  }
  if (count < 0)
    result = -EIO;
  if (close(destination) < 0)
    result = -EIO;
  close(source);
  if (result) {
    return result;
  }
  remove(tempPath);
  return 0;
}

int commitConfigFile(const char *tempPath, const char *path) {
  char buffer[256];
  return commitConfigFileBuffered(tempPath, path, buffer, sizeof(buffer));
}

static int readLastTitleFile(const char *path, char *titlePath, size_t titlePathSize,
                             uint32_t *timestamp) {
  char candidate[PATH_MAX + 1];
  int fd = open(path, O_RDONLY);
  int fileSize;
  size_t pathLength;
  uint32_t candidateTimestamp;

  if (fd < 0)
    return fd;
  fileSize = lseek(fd, 0, SEEK_END);
  if (fileSize < (int)(sizeof(candidateTimestamp) + 1) ||
      fileSize > (int)(sizeof(candidateTimestamp) + PATH_MAX)) {
    close(fd);
    return -EFBIG;
  }
  pathLength = (size_t)fileSize - sizeof(candidateTimestamp);
  if (pathLength >= titlePathSize || lseek(fd, 0, SEEK_SET) < 0 ||
      readAll(fd, &candidateTimestamp, sizeof(candidateTimestamp)) ||
      readAll(fd, candidate, pathLength)) {
    close(fd);
    return -EIO;
  }
  close(fd);
  candidate[pathLength] = '\0';
  memcpy(titlePath, candidate, pathLength + 1);
  *timestamp = candidateTimestamp;
  return 0;
}

// Gets last launched title path into titlePath
// Searches for the latest file across all mounted BDM devices
int getLastLaunchedTitle(char *titlePath, size_t titlePathSize) {
  char targetPath[PATH_MAX];
  uint32_t maxTimestamp = 0;
  int found = 0;

  if (titlePath == NULL || titlePathSize == 0)
    return -EINVAL;
  titlePath[0] = '\0';
  for (int i = 0; i < MAX_DEVICES; i++) {
    struct DeviceMapEntry *device;
    const char *paths[] = {lastTitlePath, lastTitleTempPath};
    if (deviceModeMap[i].mode == MODE_NONE || deviceModeMap[i].mountpoint == NULL) {
      break;
    }
    device = deviceModeMap[i].metadev ? deviceModeMap[i].metadev : &deviceModeMap[i];

    for (size_t pathIndex = 0; pathIndex < sizeof(paths) / sizeof(paths[0]); pathIndex++) {
      char candidate[PATH_MAX + 1];
      uint32_t timestamp;
      int pathResult = buildConfigFilePath(targetPath, sizeof(targetPath), device->mountpoint,
                                           paths[pathIndex]);
      if (pathResult || readLastTitleFile(targetPath, candidate, sizeof(candidate), &timestamp))
        continue;
      if (!found || timestamp >= maxTimestamp) {
        strlcpy(titlePath, candidate, titlePathSize);
        maxTimestamp = timestamp;
        found = 1;
      }
    }
  }
  return found ? 0 : -ENOENT;
}

// Writes last launched title path into lastTitle file on title mountpoint
int updateLastLaunchedTitle(struct DeviceMapEntry *device, char *titlePath) {
  if (device->metadev) { // Fallback to metadata device if set
    device = device->metadev;
  }

  char targetPath[PATH_MAX];
  char tempPath[PATH_MAX];
  if (buildConfigFilePath(targetPath, sizeof(targetPath), device->mountpoint, NULL))
    return -ENAMETOOLONG;

  // Make sure config directory exists
  struct stat st;
  if (stat(targetPath, &st) == -1) {
    mkdir(targetPath, 0777);
  }

  // Append last title file path
  if (buildConfigFilePath(targetPath, sizeof(targetPath), device->mountpoint, lastTitlePath) ||
      buildConfigFilePath(tempPath, sizeof(tempPath), device->mountpoint, lastTitleTempPath))
    return -ENAMETOOLONG;

  // Stage the complete record before replacing the prior known-good file.
  int fd = open(tempPath, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd < 0) {
    return -ENOENT;
  }

  // Write timestamp
  uint32_t timestamp = getTimestamp();
  if (writeAll(fd, &timestamp, sizeof(timestamp))) {
    close(fd);
    remove(tempPath);
    return -EIO;
  }

  // Write path without the mountpoint
  int mountpointLen = getRelativePathIdx(titlePath);
  if (mountpointLen < 0)
    mountpointLen = 0; // Write path as-is

  size_t writeLen = strlen(titlePath) + 1 - mountpointLen;
  if (writeLen > PATH_MAX || writeAll(fd, titlePath + mountpointLen, writeLen)) {
    close(fd);
    remove(tempPath);
    return -EIO;
  }
  close(fd);

  // Readers also accept the temporary path, so interrupted replacement cannot
  // discard the newly completed record even on filesystems without overwrite-rename.
  remove(targetPath);
  if (rename(tempPath, targetPath)) {
    return -EIO;
  }
  return 0;
}

// Generates ArgumentList from global config file located at targetMounpoint (usually ISO full path)
int getGlobalLaunchArguments(ArgumentList *result, struct DeviceMapEntry *device) {
  if (device->metadev) { // Fallback to metadata device if set
    device = device->metadev;
  }

  char targetPath[PATH_MAX];
  if (buildConfigFilePath(targetPath, sizeof(targetPath), device->mountpoint, globalOptionsPath))
    return -ENAMETOOLONG;
  int ret = loadArgumentList(result, device, targetPath);
  Argument *curArg = result->first;
  while (curArg != NULL) {
    curArg->isGlobal = 1;
    curArg = curArg->next;
  }
  return ret;
}

static int titleConfigFileMissing(const char *path) {
  if (strncmp(path, "udpfs0:", 7)) return configFileMissing(path);
  // Some UDPFS servers return EIO from GETSTAT for absent files.
  int fd = open(path, O_RDONLY);
  if (fd < 0) return errno == ENOENT;
  close(fd);
  return 0;
}

// A missing preference lets the normal defaults apply. An unreadable
// preference must not silently select a different core at launch.
static int readGamePreference(Target *target, const char *temp, const char *primary,
                              const char *on, const char *off) {
  if (!target || !target->device) return -EINVAL;
  struct DeviceMapEntry *device = target->device->metadev ?
                                  target->device->metadev : target->device;
  if (!device->mountpoint) return -EINVAL;
  const char *paths[] = {temp, primary};
  char path[PATH_MAX], value[16];
  for (int i = 0; i < 2; i++) {
    if (buildConfigFilePath(path, sizeof(path), device->mountpoint, paths[i]))
      return -ENAMETOOLONG;
    FILE *file = fopen(path, "r");
    if (!file) {
      if (!titleConfigFileMissing(path)) return -EIO;
      continue;
    }
    int readable = fgets(value, sizeof(value), file) != NULL;
    int error = ferror(file);
    if (fclose(file) || error) return -EIO;
    if (readable) {
      value[strcspn(value, "\r\n")] = '\0';
      if (!strcmp(value, on)) return 1;
      if (!strcmp(value, off)) return 0;
    }
    if (i) return -EINVAL;
  }
  return -ENOENT;
}

int writePreferenceLine(Target *target, const char *temp, const char *primary, const char *value) {
  if (!target || !target->device) return -EINVAL;
  struct DeviceMapEntry *device = target->device->metadev ?
                                  target->device->metadev : target->device;
  if (!device->mountpoint) return -EINVAL;
  char directory[PATH_MAX], path[PATH_MAX], tempPath[PATH_MAX];
  struct stat st;
  if (buildConfigFilePath(directory, sizeof(directory), device->mountpoint, NULL) ||
      buildConfigFilePath(path, sizeof(path), device->mountpoint, primary) ||
      buildConfigFilePath(tempPath, sizeof(tempPath), device->mountpoint, temp))
    return -ENAMETOOLONG;
  if (stat(directory, &st) == -1 && mkdir(directory, 0777)) return -EIO;
  FILE *file = fopen(tempPath, "w");
  if (!file) return -EIO;
  int written = fprintf(file, "%s\n", value);
  if (fclose(file) || written < 0) {
    remove(tempPath);
    return -EIO;
  }
  return commitConfigFile(tempPath, path);
}

static int readLogoPreference(Target *target) {
  return readGamePreference(target, ps2LogoTempPath, ps2LogoPath, "on", "off");
}

int loadPS2LogoEnabled(Target *target) {
  return readLogoPreference(target) != 0;
}

int savePS2LogoEnabled(Target *target, int enabled) {
  return writePreferenceLine(target, ps2LogoTempPath, ps2LogoPath, enabled ? "on" : "off");
}

static int readGameCorePreference(Target *target) {
  return readGamePreference(target, gameCoreTempPath, gameCorePath, "opl", "neutrino");
}

int loadGameCoreOpl(Target *target) {
  int saved = readGameCorePreference(target);
  if (saved >= 0)
    return saved;
  if (target == NULL || target->device == NULL)
    return 0;
  ArgumentList *global = calloc(1, sizeof(*global));
  if (global == NULL)
    return 0;
  int result = getGlobalLaunchArguments(global, target->device);
  if (result) {
    freeArgumentList(global);
    return 0;
  }
  Argument *core = getArgument(global, "luna_core");
  int opl = core != NULL && !core->isDisabled && core->value != NULL &&
            !strcmp(core->value, "opl");
  freeArgumentList(global);
  return opl;
}

int saveGameCoreOpl(Target *target, int opl) {
  return writePreferenceLine(target, gameCoreTempPath, gameCorePath, opl ? "opl" : "neutrino");
}

uint32_t configChecksum(uint32_t hash, const char *bytes, size_t length) {
  for (size_t i = 0; i < length; i++)
    hash = (hash ^ (unsigned char)bytes[i]) * 16777619U;
  return hash;
}

// A complete footer distinguishes a published recovery copy from an interrupted
// copy. A read error is distinct from an absent or incomplete copy.
static int gameOptionsBackupStatus(const char *path) {
  FILE *file = fopen(path, "rb");
  if (!file) return titleConfigFileMissing(path) ? 0 : -EIO;
  char line[PATH_MAX + 64], expected[64];
  uint32_t hash = 2166136261U;
  int valid = 0;
  for (;;) {
    if (!fgets(line, sizeof(line), file)) {
      if (!feof(file)) valid = -EIO;
      break;
    }
    if (!strncmp(line, "# LUNA_CONFIG_BACKUP ", 21)) {
      snprintf(expected, sizeof(expected), "# LUNA_CONFIG_BACKUP %08x\n", (unsigned)hash);
      valid = !strcmp(line, expected) && fgetc(file) == EOF;
      break;
    }
    hash = configChecksum(hash, line, strlen(line));
  }
  if (ferror(file)) valid = -EIO;
  return fclose(file) ? -EIO : valid;
}

// Both launch and MMCE conflict checks require an exact title or disc-set name.
static size_t titleConfigStemLength(const char *name) {
  size_t n = strlen(name);
  if (n > 9 && !strcmp(name + n - 9, ".yaml.bak")) return n - 9;
  if (n > 5 && !strcmp(name + n - 5, ".yaml")) return n - 5;
  return 0;
}

static int readTitleArguments(ArgumentList *result, Target *target, int *cheatSettingsAbsent) {
  struct DeviceMapEntry *device = target->device->metadev ? target->device->metadev : target->device;
  char directoryPath[PATH_MAX + 1];
  int status = buildConfigFilePath(directoryPath, sizeof(directoryPath), device->mountpoint, NULL);
  if (status) return status;
  DIR *directory = opendir(directoryPath);
  if (!directory) {
    if (!titleConfigFileMissing(directoryPath)) return -EIO;
    if (cheatSettingsAbsent) *cheatSettingsAbsent = 1;
    return 0;
  }

  char setName[48];
  if (target->discs && target->discs->key[0])
    snprintf(setName, sizeof(setName), "PS1SET-%s", target->discs->key);
  const char *configName = target->discs && target->discs->key[0] ? setName : target->name;
  size_t nameLength = strlen(configName);
  // Check the primary and backup together, including differently cased cheat names.
  // Only a complete /LUNA listing proves absence.
  char cheatName[sizeof(LUNA_CHEAT_SETTINGS_FORMAT ".bak") + 11];
  size_t cheatLength = 0;
  if (cheatSettingsAbsent && target->platform == TARGET_PS2 &&
      target->id && strlen(target->id) == 11) {
    snprintf(cheatName, sizeof(cheatName), LUNA_CHEAT_SETTINGS_FORMAT ".bak", target->id);
    cheatLength = strlen(cheatName) - 4;
  }
  int found = 0;
  struct dirent *entry;
  errno = 0;
  while ((!found || cheatLength) && (entry = readdir(directory)) != NULL) {
    if (cheatLength && (!strcasecmp(entry->d_name, cheatName) ||
        (strlen(entry->d_name) == cheatLength && !strncasecmp(entry->d_name, cheatName, cheatLength))))
      cheatLength = 0;
    if (found || !nameLength || titleConfigStemLength(entry->d_name) != nameLength ||
        strncmp(entry->d_name, configName, nameLength))
      continue;
    if (entry->d_type == DT_DIR) {
      closedir(directory);
      return -EIO;
    }
    found = 1;
  }
  int complete = entry == NULL;
  int readError = complete && errno;
  // Some PS2 drivers return the closed descriptor on success.
  if (closedir(directory) < 0 || readError) return -EIO;
  if (complete && cheatLength) *cheatSettingsAbsent = 1;
  if (found) {
    char targetPath[PATH_MAX + 1], backup[PATH_MAX + 8];
    if (snprintf(targetPath, sizeof(targetPath), "%s/%s.yaml", directoryPath, configName) >= sizeof(targetPath) ||
        snprintf(backup, sizeof(backup), "%s.bak", targetPath) >= sizeof(backup))
      return -ENAMETOOLONG;
    // A backup remains authoritative until the entire replacement succeeds.
    status = gameOptionsBackupStatus(backup);
    if (status < 0) return status;
    if (status) return loadArgumentList(result, device, backup);
    status = loadArgumentList(result, device, targetPath);
    if (status != -ENOENT) return status;
  }
  if (target->discs && target->discs->count && !target->discs->error[0]) {
    // Inherit Disc 1's existing compatibility choice until the set is saved.
    char memberName[256];
    const char *member = strrchr(target->discs->paths[0], '/');
    snprintf(memberName, sizeof(memberName), "%s", member ? member + 1 : target->discs->paths[0]);
    char *extension = strrchr(memberName, '.'); if (extension) *extension = 0;
    Target first = *target; first.discs = NULL; first.name = memberName;
    return getTitleLaunchArguments(result, &first);
  }
  return 0;
}

int getTitleLaunchArguments(ArgumentList *result, Target *target) {
  return readTitleArguments(result, target, NULL);
}

// UDPFS honors O_TRUNC on create and overwrite. Leave the destination in
// place until the write opens it. Other drivers can retain old trailing bytes.
static int prepareTitleConfigWrite(const char *path) {
  if (!strncmp(path, "udpfs0:", 7)) return 0;
  return remove(path) && !configFileMissing(path) ? -EIO : 0;
}

// Saves title launch arguments to title-specific config file.
// '$' before the argument name is used as 'disabled' flag.
// Empty value means that the argument is empty, but still should be used without the value.
static int writeTitleArgumentsFile(Target *target, ArgumentList *options,
                                    const char *path, int recovery) {
  if (prepareTitleConfigWrite(path)) return -EIO;
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd < 0) return -EIO;
  // Write each argument into the file
  char lineBuffer[PATH_MAX + 1];
  int len = 0;
  int ret = 0;
  uint32_t hash = 2166136261U;
  Argument *tArg = options->first;
  while (tArg != NULL) {
    len = 0;
    // Skip enabled global arguments
    // Write disabled global arguments as disabled empty arguments
    if (!tArg->isGlobal) {
      // Check if arg is a file path and trim mountpoint
      const char *value = tArg->value ? tArg->value : "";
      if (!strcmp(tArg->arg, "mc0") || !strcmp(tArg->arg, "mc1"))
        value = storageVMCRelativePath(target->device, value);
      else {
        len = tArg->value ? getRelativePathIdx(tArg->value) : 0;
        if (len > 0) value += len;
      }
      len = snprintf(lineBuffer, sizeof(lineBuffer), "%s%s: %s\n", (tArg->isDisabled) ? "$" : "", tArg->arg,
                     value);
    } else if (tArg->isDisabled && strcmp(tArg->arg, "logo")) {
      // The disabled library logo default is not a per-game override.
      len = snprintf(lineBuffer, sizeof(lineBuffer), "$%s:\n", tArg->arg);
    }
    if (len > 0) {
      if ((size_t)len >= sizeof(lineBuffer)) {
        ret = -ENAMETOOLONG;
        goto out;
      }
      if (writeAll(fd, lineBuffer, len)) {
        ret = -EIO;
        goto out;
      }
      hash = configChecksum(hash, lineBuffer, (size_t)len);
    }
    tArg = tArg->next;
  }
  if (recovery) {
    len = snprintf(lineBuffer, sizeof(lineBuffer), "# LUNA_CONFIG_BACKUP %08x\n", (unsigned)hash);
    ret = writeAll(fd, lineBuffer, (size_t)len);
  }
out:
  if (close(fd) < 0 && !ret)
    ret = -EIO;
  return ret;
}

int updateTitleLaunchArguments(Target *target, ArgumentList *options) {
  struct DeviceMapEntry *device = target->device;
  if (device->metadev) { // Fallback to metadata device if set
    device = device->metadev;
  }

  // Build file path
  char lineBuffer[PATH_MAX + 1];
  if (buildConfigFilePath(lineBuffer, sizeof(lineBuffer), device->mountpoint, NULL))
    return -ENAMETOOLONG;
  struct stat st;
  if (stat(lineBuffer, &st) == -1 && mkdir(lineBuffer, 0777))
    return -EIO;
  char filename[PATH_MAX + 1];
  char setName[48];
  if (target->discs && target->discs->key[0])
    snprintf(setName, sizeof(setName), "PS1SET-%s", target->discs->key);
  const char *configName = target->discs && target->discs->key[0] ? setName : target->name;
  if (snprintf(filename, sizeof(filename), "%s.yaml", configName) >= sizeof(filename))
    return -ENAMETOOLONG;
  if (buildConfigFilePath(lineBuffer, sizeof(lineBuffer), device->mountpoint, filename))
    return -ENAMETOOLONG;

  char path[PATH_MAX + 1], stage[PATH_MAX + 8];
  char backup[PATH_MAX + 8], backupStage[PATH_MAX + 16];
  strcpy(path, lineBuffer);
  if (snprintf(stage, sizeof(stage), "%s.tmp", path) >= sizeof(stage) ||
      snprintf(backup, sizeof(backup), "%s.bak", path) >= sizeof(backup) ||
      snprintf(backupStage, sizeof(backupStage), "%s.bak.tmp", path) >= sizeof(backupStage))
    return -ENAMETOOLONG;

  // Preserve the previous loaded choice, including legacy files and disc-set
  // inheritance. Publish the recovery file only after it is completely written.
  ArgumentList *previous = calloc(1, sizeof(*previous));
  if (!previous) return -ENOMEM;
  int status = getTitleLaunchArguments(previous, target);
  if (!status) status = gameOptionsBackupStatus(backup);
  int result = status < 0 ? status : writeTitleArgumentsFile(target, options, stage, 0);
  if (!result && !status) {
    result = writeTitleArgumentsFile(target, previous, backupStage, 1);
    if (!result) result = prepareTitleConfigWrite(backup);
    if (!result) result = commitConfigFile(backupStage, backup);
    if (!result && gameOptionsBackupStatus(backup) != 1) result = -EIO;
  }
  freeArgumentList(previous);
  if (result) return result;
  if (prepareTitleConfigWrite(path)) return -EIO;
  result = commitConfigFile(stage, path);
  if (result) return result;
  // Removing the recovery file publishes the new choice to readers.
  return remove(backup) && !titleConfigFileMissing(backup) ? -EIO : 0;
}

static void clearArguments(ArgumentList *list) {
  while (list->last) {
    Argument *arg = list->last;
    list->last = arg->prev;
    free(arg->arg);
    free(arg->value);
    free(arg);
  }
  *list = (ArgumentList){0};
}

int loadArgumentList(ArgumentList *options, struct DeviceMapEntry *device, char *filePath) {
  *options = (ArgumentList){0};
  FILE *file = fopen(filePath, "r");
  if (!file)
    return !device || titleConfigFileMissing(filePath) ? -ENOENT : -EIO;

  int result = parseOptionsFile(options, file, device);
  if (fclose(file) && !result) result = -EIO;
  if (result) clearArguments(options);
  return result;
}

// Parses file into ArgumentList. Result may contain parsed arguments even if an error is returned.
// Adds mountpoint with the deviceNumber to arguments values that start with \ or /
static int parseOptionsFile(ArgumentList *result, FILE *file, struct DeviceMapEntry *device) {
  char lineBuffer[PATH_MAX + 1];
  while (fgets(lineBuffer, sizeof(lineBuffer), file)) {
    if (device && !strchr(lineBuffer, '\n') && !feof(file)) return -ENAMETOOLONG;
    char *argPtr = lineBuffer;
    while (isspace((unsigned char)*argPtr)) ++argPtr;
    if (!*argPtr || *argPtr == '#') continue;

    char *valuePtr = strchr(argPtr, ':');
    if (!valuePtr) {
      if (device) return -EINVAL;
      continue;
    }
    char *end = valuePtr++;
    while (end > argPtr && isspace((unsigned char)end[-1])) --end;
    *end = '\0';
    while (isspace((unsigned char)*valuePtr)) ++valuePtr;
    end = valuePtr + strcspn(valuePtr, "#\r\n");
    while (end > valuePtr && isspace((unsigned char)end[-1])) --end;
    *end = '\0';

    // Admit only the supported frontend metadata; it is filtered at handoff.
    const char *name = argPtr[0] == '$' ? argPtr + 1 : argPtr;
    // Neutrino treats every argument starting with -dbc as a debug request.
    if (!strncmp(name, "dbc", 3)) continue;
    if (!*name) {
      if (device) return -EINVAL;
      continue;
    }
    // Both loaders must see the same slot that the frontend checked.
    if (device && (!strcmp(name, "mc0") || !strcmp(name, "mc1")) && getArgument(result, name))
      return -EINVAL;
    if (device && argPtr[0] != '$' && !strcmp(name, "luna_core") &&
        strcmp(valuePtr, "opl") && strcmp(valuePtr, "neutrino")) return -EINVAL;
    if (!strncmp(name, "luna_", 5) &&
        strcmp(name, "luna_ps1_code_validation") &&
        strcmp(name, "luna_ps1_hdtv_fix") &&
        strcmp(name, "luna_ps1_start_disc") &&
        strcmp(name, "luna_neutrino_disable_igr") &&
        strcmp(name, "luna_core") && strcmp(name, "luna_opl_compat") &&
        strcmp(name, "luna_opl_gsm") && strcmp(name, "luna_opl_field_flip"))
      continue;

    char *path = NULL;
    if (device && (*valuePtr == '/' || *valuePtr == '\\')) {
      path = malloc(strlen(device->mountpoint) + strlen(valuePtr) + 1);
      if (!path) return -ENOMEM;
      strcpy(path, device->mountpoint);
      strcat(path, valuePtr);
    }
    Argument *arg = insertArgument(result, name, path ? path : valuePtr);
    free(path);
    if (!arg) return -ENOMEM;
    arg->isDisabled = argPtr[0] == '$';
  }
  if (ferror(file) || !feof(file)) {
    return -EIO;
  }

  return 0;
}

void freeArgumentList(ArgumentList *result) {
  if (!result) return;
  clearArguments(result);
  free(result);
}

Argument *insertArgument(ArgumentList *target, const char *argName, const char *value) {
  Argument *arg = calloc(1, sizeof(*arg));
  if (!arg) return NULL;
  if (argName) arg->arg = strdup(argName);
  if (value) arg->value = strdup(value);
  if ((argName && !arg->arg) || (value && !arg->value)) {
    free(arg->arg);
    free(arg->value);
    free(arg);
    return NULL;
  }
  appendArgument(target, arg);
  return arg;
}

// Appends arg to the end of target
void appendArgument(ArgumentList *target, Argument *arg) {
  target->total++;

  if (!target->first) {
    target->first = arg;
  } else {
    target->last->next = arg;
    arg->prev = target->last;
  }
  target->last = arg;
}

// Consume the global list without copying strings. A disabled empty title
// flag inherits the value but stays disabled, including explicit logo/core overrides.
static void mergeGlobalArguments(ArgumentList *title, ArgumentList *global) {
  if (!title->first) {
    *title = *global;
    *global = (ArgumentList){0};
    return;
  }
  while (global->first) {
    Argument *arg = global->first;
    global->first = arg->next;
    Argument *override = getArgument(title, arg->arg);
    if (!override) {
      arg->next = NULL;
      appendArgument(title, arg);
      continue;
    }
    if (override->isDisabled && !override->value[0]) {
      free(override->value);
      override->value = arg->value;
      arg->value = NULL;
      override->isGlobal = strcmp(arg->arg, "logo") && strcmp(arg->arg, "luna_core");
    }
    free(arg->arg);
    free(arg->value);
    free(arg);
  }
  *global = (ArgumentList){0};
}

int isPS2FileCard(const Argument *argument) {
  return (!strcmp(argument->arg, "mc0") || !strcmp(argument->arg, "mc1")) &&
         argument->value && *argument->value && strcmp(argument->value, "no");
}

static int activeFileCards(ArgumentList *arguments) {
  int slots = 0;
  for (Argument *a = arguments->first; a; a = a->next)
    if (!a->isDisabled && isPS2FileCard(a)) slots |= !strcmp(a->arg, "mc0") ? 1 : 2;
  return slots;
}

// Confirm candidates with the same lookup used at launch. A disabled title
// override still takes priority over a file card inherited from global.yaml.
static int checkTitleCards(Target *target, int inherited, Target **conflict) {
  ArgumentList *title = calloc(1, sizeof(*title));
  if (!title) return -ENOMEM;
  int result = getTitleLaunchArguments(title, target);
  if (!result && (activeFileCards(title) ||
                  ((inherited & 1) && !getArgument(title, "mc0")) ||
                  ((inherited & 2) && !getArgument(title, "mc1"))))
    *conflict = target;
  freeArgumentList(title);
  return result;
}

// Enumerate settings once instead of searching the directory for every game.
static int checkDeviceCards(TargetList *library, struct DeviceMapEntry *device, Target **conflict) {
  struct DeviceMapEntry *meta = device->metadev ? device->metadev : device;
  ArgumentList *global = calloc(1, sizeof(*global));
  if (!global) return -ENOMEM;
  int result = getGlobalLaunchArguments(global, device);
  int inherited = activeFileCards(global);
  freeArgumentList(global);
  if (result && result != -ENOENT) return result;
  result = 0;
  if (inherited) {
    for (Target *t = library->first; t; t = t->next) {
      if (t->platform != TARGET_PS2 || t->device != device) continue;
      result = checkTitleCards(t, inherited, conflict);
      if (result || *conflict) return result;
    }
    return 0;
  }

  char path[PATH_MAX + 1];
  if (buildConfigFilePath(path, sizeof(path), meta->mountpoint, NULL))
    return -ENAMETOOLONG;
  DIR *dir = opendir(path);
  if (!dir) return titleConfigFileMissing(path) ? 0 : -EIO;
  while (!result && !*conflict) {
    errno = 0;
    struct dirent *entry = readdir(dir);
    if (!entry) {
      if (errno) result = -EIO;
      break;
    }
    const char *name = entry->d_name;
    size_t length = titleConfigStemLength(name);
    if (entry->d_type == DT_DIR || !length) continue;
    for (Target *t = library->first; t; t = t->next) {
      if (t->platform != TARGET_PS2 || t->device != device ||
          strlen(t->name) != length || strncmp(name, t->name, length)) continue;
      result = buildConfigFilePath(path, sizeof(path), meta->mountpoint, name);
      if (result) break;
      ArgumentList *candidate = calloc(1, sizeof(*candidate));
      if (!candidate) { result = -ENOMEM; break; }
      result = loadArgumentList(candidate, meta, path);
      int active = activeFileCards(candidate);
      freeArgumentList(candidate);
      // A malformed candidate may be superseded. Check the same record
      // launch would read before rejecting the title.
      if (result == -EINVAL || result == -ENAMETOOLONG || (!result && active))
        result = checkTitleCards(t, 0, conflict);
      break;
    }
  }
  if (closedir(dir) < 0 && !result) result = -EIO;
  return result;
}

int findPS2FileCardConflict(TargetList *library, ModeType enabled, Target **conflict) {
  *conflict = NULL;
  if (!library) return 0;
  struct DeviceMapEntry *checked[MAX_DEVICES];
  int count = 0;
  for (Target *t = library->first; t; t = t->next) {
    if (t->platform != TARGET_PS2 || !t->device || !(t->device->mode & enabled)) continue;
    int i = 0;
    while (i < count && checked[i] != t->device) ++i;
    if (i < count) continue;
    if (count == MAX_DEVICES) return -EOVERFLOW;
    checked[count++] = t->device;
    int result = checkDeviceCards(library, t->device, conflict);
    if (result || *conflict) return result;
  }
  return 0;
}

// Retrieves argument from the list
Argument *getArgument(ArgumentList *target, const char *argumentName) {
  Argument *arg = target->first;
  while (arg != NULL) {
    if (!strcmp(arg->arg, argumentName)) {
      return arg;
    }
    arg = arg->next;
  }
  return NULL;
}

// Loads both global and title launch arguments, returning pointer to a merged list
ArgumentList *loadLaunchArgumentLists(Target *target) {
  ArgumentList global = {0};
  ArgumentList *result = calloc(1, sizeof(*result));
  if (!result) return NULL;
  int status = getGlobalLaunchArguments(&global, target->device);
  if (status && status != -ENOENT) goto fail;
  int globalOpl = readGameCorePreference(target);
  if (globalOpl == -ENOENT) {
    Argument *core = getArgument(&global, "luna_core");
    globalOpl = core && !core->isDisabled && !strcmp(core->value, "opl");
  }

  int globalLogo = readLogoPreference(target);
  if (globalLogo == -ENOENT) globalLogo = 1;
  if (globalOpl < 0 || globalLogo < 0) goto fail;

  int cheatSettingsAbsent = 0;
  if (readTitleArguments(result, target, &cheatSettingsAbsent)) goto fail;
  mergeGlobalArguments(result, &global);
  result->cheatSettingsAbsent = cheatSettingsAbsent;
  result->defaultOpl = globalOpl;
  result->defaultLogo = globalLogo;
  if (!lunaApplyGlobalGameCore(result, globalOpl) ||
      !lunaApplyGlobalPS2Logo(result, globalLogo)) goto fail;
  if (target->platform == TARGET_PS2 && STORAGE_SETTINGS.ps2VirtualCards) {
    for (int slot = 0; slot < 2; ++slot) {
      const char *name = slot ? "mc1" : "mc0";
      char path[LUNA_VMC_PATH];
      if (getArgument(result, name)) continue;
      status = storagePS2SharedCardPath(target->device, slot, path, sizeof(path));
      if (status == -EINVAL) continue; // This storage type has no file cards.
      if (status) goto fail;
      Argument *card = insertArgument(result, name, path);
      if (!card) goto fail;
      card->isGlobal = 1;
    }
  }
  return result;

fail:
  clearArguments(&global);
  freeArgumentList(result);
  return NULL;
}

// Generates 32-bit timestamp from RTC.
// Will wrap around every 64th year
uint32_t getTimestamp() {
  // Initialize libcdvd to get timestamp
  if (sceCdInit(SCECdINoD)) {
    // Read clock
    sceCdCLOCK time;
    sceCdReadClock(&time);
    sceCdInit(SCECdEXIT);

    // Pack date into 32-bit timestamp
    // Y   26 M 22 D  17 H  12 M    6 S    0
    // 111111 1111 11111 11111 111111 111111
    uint32_t sum = ((uint32_t)btoi(time.year)) << 26 |        // Year
                   ((uint32_t)btoi(time.month) & 0xF) << 22 | // Month
                   ((uint32_t)btoi(time.day)) << 17 |         // Day
                   ((uint32_t)btoi(time.hour)) << 12 |        // Hour
                   ((uint32_t)btoi(time.minute)) << 6 |       // Minute
                   (btoi(time.second) & 0x3F);                // Second
    return sum;
  }
  return 0;
}
