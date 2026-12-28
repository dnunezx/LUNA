#ifndef _TARGET_H_
#define _TARGET_H_

#include "common.h"
#include <stdint.h>

// Defined in devices.h
struct DeviceMapEntry;

typedef enum { TARGET_PS2 = 0, TARGET_PS1 = 1 } TargetPlatform;
typedef enum { TARGET_ALL = 0, TARGET_PS2_ONLY, TARGET_PS1_ONLY } TargetFilter;

// Disc sets use volume-relative member paths. Automatic sets keep Disc 1
// as the real target path and have no playlist file to edit or remove.
// Kept independent of PSXCore headers so builds without the core still work.
#define LUNA_DISC_LIMIT 4
#define LUNA_DISC_PATH_BYTES 256
typedef struct {
  char key[33];
  unsigned count;
  unsigned automatic;
  char paths[LUNA_DISC_LIMIT][LUNA_DISC_PATH_BYTES];
  char serials[LUNA_DISC_LIMIT][12];
  char error[112];
} TargetDiscSet;

// An entry in TargetList
typedef struct Target {
  uint16_t idx;           // ISO index (monotonically increasing). Used to uniquely identify the list entry
  char *fullPath;         // Full path to ISO
  char *name;             // Target name (extracted from file name)
  char *id;               // Title ID
  struct DeviceMapEntry *device; // Device entry
  TargetPlatform platform;
  TargetDiscSet *discs;  // Owned; NULL for an ordinary single-image target.

  struct Target *prev; // Previous target in the list
  struct Target *next; // Next target in the list
} Target;

// A linked list of launch candidates
typedef struct {
  int total;     // Total number of targets
  Target *first; // First target
  Target *last;  // Last target
  Target **byIndex; // Owned pointer array; entries remain owned by the linked list.
  int indexCapacity;
  int borrowed; // Filtered views borrow targets and must never free or relink them.
} TargetList;

// Metadata keys are relative to the metadata device, including stable PS1 set IDs.
#define TARGET_SET_PATH_BYTES 64
typedef struct {
  const char *path;
  Target *target;
} TargetKey;

struct DeviceMapEntry *targetMetadataDevice(const Target *target);
const char *targetMetadataKey(const Target *target, char setPath[TARGET_SET_PATH_BYTES]);
// Returns a count or negative error. Free the array once, never the borrowed paths.
int buildTargetLookup(const TargetList *titles, TargetKey **entries);
int findTargetMatches(const TargetKey *entries, int count, const struct DeviceMapEntry *device,
                      const char *path, const TargetKey **matches);

// Completely frees TargetList. Passed pointer will not be valid after this function executes
void freeTargetList(TargetList *result);

// Finds target with given index in the list and returns a pointer to it
Target *getTargetByIdx(TargetList *targets, int idx);

// Makes and returns a deep copy of src without prev/next pointers.
Target *copyTarget(Target *src);

// Collect titles without sorting; mutation discards any existing index.
void appendTarget(TargetList *result, Target *title);
// Build constant-time lookups in current order, assigning canonical indexes.
int buildTargetIndex(TargetList *result);
// Sort once, preserving discovery order for equal case-insensitive names.
int sortTargetList(TargetList *result);

// Borrowed, indexed views retain canonical target IDs and never relink games.
TargetList *createTargetView(const TargetList *source);
int filterTargetView(TargetList *view, const TargetList *source,
                     TargetFilter platform, const uint8_t *favorites);
// Filtered views keep library order. Return the first row at or after this ID.
int targetViewLowerBound(const TargetList *view, int originalIndex);
int targetViewIndex(const TargetList *view, const Target *target);
const char *targetFilterLabel(TargetFilter filter);

// Removes and frees Target, decrements total and invalidates the index.
Target *freeTarget(TargetList *targetList, Target *target);

#endif
