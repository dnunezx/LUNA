// LUNA 2026
#ifndef _OPTIONS_H_
#define _OPTIONS_H_

#include "devices/devices.h"
#include "target.h"
#include <ps2sdkapi.h>

// Location of configuration directory relative to storage mountpoint
extern const char BASE_CONFIG_PATH[];
extern const size_t BASE_CONFIG_PATH_LEN;

// An entry in ArgumentList
typedef struct Argument {
  char *arg;   // Argument
  char *value; // Argument value
  int isDisabled;
  int isGlobal;

  struct Argument *prev; // Previous argument in the list
  struct Argument *next; // Next argument in the list
} Argument;

// Tests the value even for disabled arguments, so the UI can check before enabling one.
int isPS2FileCard(const Argument *argument);
int findPS2FileCardConflict(TargetList *library, ModeType enabled, Target **conflict);

// A linked list of options from config file
typedef struct {
  int total;       // Total number of arguments
  Argument *first; // First argument
  Argument *last;  // Last argument
  // Only valid for the launch or Game Options entry that scanned this directory.
  int cheatSettingsAbsent;
  // Game Options uses the same drive defaults as the merged launch settings.
  int defaultOpl, defaultLogo;
} ArgumentList;

// Writes full path to targetFileName into targetPath.
// If targetFileName is NULL, will return path to config directory
int buildConfigFilePath(char *targetPath, size_t targetSize, const char *targetMountpoint,
                        const char *targetFileName);
// Returns true when the storage driver confirms a config file is absent.
int configFileMissing(const char *path);
uint32_t configChecksum(uint32_t hash, const char *bytes, size_t length);
// Copy a completed temporary config file into place before removing the temporary copy.
int commitConfigFile(const char *tempPath, const char *path);
// Same staged copy using the caller's scratch space for larger records.
int commitConfigFileBuffered(const char *tempPath, const char *path, void *buffer, size_t capacity);
int writePreferenceLine(Target *target, const char *temp, const char *primary, const char *value);

// Packed date/time from the PS2 real-time clock; zero if unavailable.
uint32_t getTimestamp(void);

// Gets last launched title path into titlePath
// Searches for the latest file across all mounted BDM devices
int getLastLaunchedTitle(char *titlePath, size_t titlePathSize);

// Writes last launched title path into lastTitle file on title mountpoint
int updateLastLaunchedTitle(struct DeviceMapEntry *device, char *titlePath);

// Generates ArgumentList from global config file located on device
// Will reinitialize result without clearing existing contents. On error, result is empty.
int getGlobalLaunchArguments(ArgumentList *result, struct DeviceMapEntry *device);

// Generates ArgumentList from title-specific config file.
// Will reinitialize result without clearing existing contents. On error, result is empty.
int getTitleLaunchArguments(ArgumentList *result, Target *target);

// Saves title launch arguments to title-specific config file.
// '$' before the argument name is used as 'disabled' flag.
// Empty value means that the argument is empty, but still should be used without the value.
int updateTitleLaunchArguments(Target *target, ArgumentList *options);

// Library-wide PS2 startup logo preference. Defaults to enabled.
int loadPS2LogoEnabled(Target *target);
int savePS2LogoEnabled(Target *target, int enabled);

// Drive-wide game core preference. Neutrino is the default.
int loadGameCoreOpl(Target *target);
int saveGameCoreOpl(Target *target, int enabled);

// Release entries without freeing the list itself.
void clearArguments(ArgumentList *list);

// Completely frees ArgumentList. Passed pointer will not be valid after this function executes
void freeArgumentList(ArgumentList *result);

// Retrieves argument from the list
Argument *getArgument(ArgumentList *target, const char *argumentName);

// Creates new argument and inserts it into the list
Argument *insertArgument(ArgumentList *target, const char *argumentName, const char *value);

// Appends arg to the end of target
void appendArgument(ArgumentList *target, Argument *arg);

// Returns NULL on a read or allocation error. Missing files use defaults.
ArgumentList *loadLaunchArgumentLists(Target *target);

// Parses options file into ArgumentList
int loadArgumentList(ArgumentList *options, struct DeviceMapEntry *device, char *filePath);

#endif
