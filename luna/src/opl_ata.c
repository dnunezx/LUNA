// Device-specific game handoff derived from the pinned Open PS2 Loader fork.
// Source reference: opl/src/{bdmsupport,supportbase,system,ioprp}.c.
#include "opl_ata.h"
#include "core_paths.h"
#include "opl_ata_abi.h"
#include "opl_devices.h"
#include "quick_play.h"
#include "igr_return.h"
#include "opl_logo.h"
#include "opl_vmc.h"
#include "common.h"
#include "storage.h"
#include "devices/devices.h"
#include "ui/ambient.h"
#include "ui/game_options.h"
#include "opl_gsm_presets.h"
#include "cheats.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <kernel.h>
#include <libcdvd.h>
#include <loadfile.h>
#include <osd_config.h>
#include <ps2sdkapi.h>
#include <sifrpc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
_off64_t lseek64(int fd, _off64_t offset, int whence);
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>

#define OPL_STORAGE_START 0x00097000u
#define OPL_STORAGE_LIMIT 0x000D0000u // Match OPL's reserved module region.
#define OPL_CORE_START 0x00084000u
#define OPL_CORE_LIMIT OPL_STORAGE_START
// The frontend linker script reserves this address onward for libkernel and ELF handoff.
// They must remain executable until ExecPS2 enters the OPL core.
#define OPL_CLEAR_END 0x000F4000u
#define OPL_PAYLOAD_LIMIT (128 * 1024)
#define OPL_MODULE_INFO(id, size) (((id) << 24) | (size))
#define ATA_DEVCTL_IS_48BIT 0x6840
#define OPL_COMPAT_ALT_READ 0x0001
#define OPL_COMPAT_SKIP_VIDEOS 0x0002
#define OPL_COMPAT_DVD_DL 0x0004
#define OPL_COMPAT_ACCURATE_READS 0x0008
#define OPL_COMPAT_ENABLE_POFF 0x0100
#define OPL_COMPAT_IOP_POFF 0x80000000u
#define OPL_COMPAT_MMCE_SHIFT 29 // Match COMPAT_LUNA_MMCE_* in OPL ee_core.h.

typedef struct {
  unsigned char ident[16];
  uint16_t type, machine;
  uint32_t version, entry, phoff, shoff, flags;
  uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} OplElfHeader;

typedef struct {
  uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
} OplElfProgram;

typedef struct {
  char name[10];
  uint16_t extinfoSize;
  uint32_t fileSize;
} OplRomdirEntry;

typedef struct {
  const char *name;
  unsigned char *data;
  size_t size;
} OplPayload;

enum { PAYLOAD_CORE, PAYLOAD_CDVDMAN, PAYLOAD_CDVDFSV, PAYLOAD_EESYNC,
       PAYLOAD_IOPRP, PAYLOAD_UDNL, PAYLOAD_IMGDRV, PAYLOAD_RESETSPU,
       PAYLOAD_EXTRA0, PAYLOAD_EXTRA1, PAYLOAD_EXTRA2, PAYLOAD_VMC, PAYLOAD_COUNT };

static OplPayload payloads[PAYLOAD_COUNT] = {
    {NULL, NULL, 0}, {NULL, NULL, 0},
    {"cdvdfsv.irx", NULL, 0}, {"eesync-nano.irx", NULL, 0},
    {"IOPRP.img", NULL, 0}, {"udnl.irx", NULL, 0},
    {"imgdrv.irx", NULL, 0}, {"resetspu.irx", NULL, 0},
    {NULL, NULL, 0}, {NULL, NULL, 0}, {NULL, NULL, 0},
    {"luna_mcemu.irx", NULL, 0},
};
static int remoteFd = -1;
static int vmcFds[2] = {-1, -1};
static OplFhiSettings *remoteSettings;
static OplCdvdSettingsBdm *discSettings;

static void freePayloads(void) {
  for (int slot = 0; slot < 2; slot++) {
    if (vmcFds[slot] >= 0) close(vmcFds[slot]);
    vmcFds[slot] = -1;
  }
  remoteSettings = NULL;
  discSettings = NULL;
  if (remoteFd >= 0) {
    close(remoteFd);
    remoteFd = -1;
  }
  for (int i = 0; i < PAYLOAD_COUNT; i++) {
    free(payloads[i].data);
    payloads[i].data = NULL;
    payloads[i].size = 0;
  }
}

static int oplNeedsVmc(const ArgumentList *arguments) {
  int needsVmc = 0;
  for (const Argument *arg = arguments->first; arg; arg = arg->next) {
    if (arg->isDisabled || !isPS2FileCard(arg)) continue;
    if (!strcmp(arg->value, "yes")) return -EINVAL; // OPL requires an image path.
    needsVmc = 1;
  }
  return needsVmc;
}

static int loadPayloads(const LunaOplDevice *device, int needsVmc) {
  payloads[PAYLOAD_CDVDMAN].name = device->cdvdman;
  for (int i = 0; i < 3; i++)
    payloads[PAYLOAD_EXTRA0 + i].name = device->modules[i];
  const char *path = lunaCoreEntryPath(LUNA_CORE_OPL);
  char module[PATH_MAX + 1];
  for (int i = 0; i < PAYLOAD_COUNT; i++) {
    if (i != PAYLOAD_CORE) {
      if (!payloads[i].name || (i == PAYLOAD_VMC && !needsVmc)) continue;
      int result = lunaCorePath(module, sizeof(module), LUNA_CORE_OPL, payloads[i].name);
      if (result) return result;
      path = module;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
      return -ENOENT;
    }
    if (fseek(file, 0, SEEK_END) ||
        (payloads[i].size = ftell(file)) == 0 ||
        payloads[i].size > OPL_PAYLOAD_LIMIT || fseek(file, 0, SEEK_SET)) {
      fclose(file);
      return -EINVAL;
    }
    payloads[i].data = malloc(payloads[i].size);
    if (payloads[i].data == NULL ||
        fread(payloads[i].data, 1, payloads[i].size, file) != payloads[i].size) {
      fclose(file);
      return -EIO;
    }
    fclose(file);
  }
  return 0;
}

static OplCdvdSettingsBdm *findCdvdSettings(void) {
  static const OplCdvdSettingsCommon marker = {
      0x68, 0x68, 0x1234, 0x39393939, "DSKID", 16, 8, 16, 0x87654321};
  OplPayload *module = &payloads[PAYLOAD_CDVDMAN];
  for (size_t offset = 0; offset + sizeof(OplCdvdSettingsBdm) <= module->size;
       offset += 4) {
    if (!memcmp(module->data + offset, &marker, sizeof(marker)))
      return (OplCdvdSettingsBdm *)(module->data + offset);
  }
  return NULL;
}

static int prepareDisc(Target *target, uint8_t compat, const LunaOplDevice *device,
                       int *logo) {
  if (target->id == NULL ||
      strlen(target->id) > 15)
    return -EINVAL;
  OplCdvdSettingsBdm *settings = findCdvdSettings();
  if (settings == NULL)
    return -EINVAL;
  discSettings = settings;
  // The on-disk marker is not a valid layer boundary for single-layer games.
  settings->common.layer1_start = 0;

  int fd = open(target->fullPath, O_RDONLY);
  if (fd < 0)
    return -ENOENT;
  int iopFd = ps2sdk_get_iop_fd(fd);
  int fragments = 0;
  _off64_t fileSize = lseek64(fd, 0, SEEK_END);
  if (fileSize < 17 * 2048 || fileSize % 2048 || fileSize / 2048 > UINT32_MAX) {
    close(fd);
    return -EINVAL;
  }
  // Some discs store raw game data beyond the ISO9660 volume. Keep the
  // descriptor's size for layer detection and use the full image for reads.
  settings->common.mediaLsnCount = (uint32_t)(fileSize / 2048);
  if (device->fileHandles) {
    OplPayload *transport = &payloads[PAYLOAD_EXTRA0 +
        (target->device->mode == MODE_UDPFS ? 2 : 0)];
    OplFhiSettings *fhi = NULL;
    for (size_t i = 0; i + sizeof(*fhi) <= transport->size; i += 4) {
      uint32_t marker;
      memcpy(&marker, transport->data + i, sizeof(marker));
      if (marker == OPL_FHI_SETTINGS_MAGIC) {
        fhi = (OplFhiSettings *)(transport->data + i);
        break;
      }
    }
    int fileId = fileXioIoctl2(iopFd, 0x80, NULL, 0, NULL, 0);
    if (fhi == NULL || fileId < 0) {
      close(fd);
      return -EINVAL;
    }
    memset(fhi, 0, sizeof(*fhi));
    fhi->devNr = target->device->index;
    for (int i = 0; i < 6; i++)
      fhi->file[i].id = -1;
    fhi->file[0].id = fileId;
    fhi->file[0].size = fileSize;
    remoteSettings = fhi;
    // Keep the server/card-side handle alive across the replacement IOP boot.
    remoteFd = fd;
  } else {
    fragments = fileXioIoctl2(iopFd, USBMASS_IOCTL_GET_FRAGLIST,
                                NULL, 0, settings->frags,
                                sizeof(settings->frags));
    if (fragments <= 0 || fragments > OPL_ATA_MAX_FRAGS) {
      close(fd);
      return -EFBIG;
    }
    char driver[8] = {0};
    int number = -1;
    int driverId = fileXioIoctl2(iopFd, USBMASS_IOCTL_GET_DRIVERNAME, NULL, 0,
                                driver, sizeof(driver) - 1);
    // HDL returns the packed driver name instead of filling the output buffer.
    if (!driver[0] && driverId >= 0)
      memcpy(driver, &driverId, sizeof(driverId));
    if (driverId < 0 ||
        strncmp(driver, device->driver, strlen(device->driver)) ||
        fileXioIoctl2(iopFd, USBMASS_IOCTL_GET_DEVICE_NUMBER, NULL, 0,
                     &number, sizeof(number)) < 0 || number < 0) {
      close(fd);
      return -ENODEV;
    }
    settings->bdDeviceId = number;
  }

  if (*logo)
    *logo = oplPrepareLogo(fd);
  static const unsigned char pvd[] = {1, 'C', 'D', '0', '0', '1'};
  uint32_t maxLba = 0;
  unsigned char descriptor[80 + sizeof(maxLba)];
  if (lseek(fd, 16 * 2048, SEEK_SET) >= 0 &&
      read(fd, descriptor, sizeof(descriptor)) == sizeof(descriptor) &&
      !memcmp(descriptor, pvd, sizeof(pvd)))
    memcpy(&maxLba, descriptor + 80, sizeof(maxLba));
  if (maxLba > 16 && lseek64(fd, (_off64_t)maxLba * 2048, SEEK_SET) >= 0 &&
      read(fd, descriptor, sizeof(pvd)) == sizeof(pvd) &&
      !memcmp(descriptor, pvd, sizeof(pvd)))
    settings->common.layer1_start = maxLba - 16;
  if (!device->fileHandles)
    close(fd);

  settings->common.NumParts = 1;
  // APA/HDL paths have no CD/DVD directory; use Neutrino's size threshold.
  int isCd = strstr(target->fullPath, "/CD/") != NULL ||
      (target->device->mode == MODE_HDL && fileSize <= 333000LL * 2048);
  settings->common.media = isCd ? SCECdPS2CD : SCECdPS2DVD;
  settings->common.flags =
      ((compat & (1U << 0)) ? OPL_COMPAT_ACCURATE_READS : 0) |
      ((compat & (1U << 1)) ? OPL_COMPAT_ALT_READ : 0) |
      ((compat & (1U << 3)) ? OPL_COMPAT_SKIP_VIDEOS : 0) |
      ((compat & (1U << 4)) ? OPL_COMPAT_DVD_DL : 0) |
      OPL_COMPAT_ENABLE_POFF;
  memset(settings->common.DiscID, 0, sizeof(settings->common.DiscID));
  settings->common.zso_cache = 0;
  settings->common.fakemodule_flags = (1 << 0) | (1 << 3) | (1 << 4) | (1 << 5);
  if (target->device->mode == MODE_USB)
    settings->common.fakemodule_flags |= 1 << 1;
  if (target->device->mode == MODE_UDPFS)
    settings->common.fakemodule_flags |= 1 << 2;
  settings->fragfile[0].frag_start = 0;
  settings->fragfile[0].frag_count = fragments;
  int lba48 = 0;
  if (target->device->mode == MODE_ATA || target->device->mode == MODE_HDL) {
    lba48 = fileXioDevctl("xhdd0:", ATA_DEVCTL_IS_48BIT, NULL, 0, NULL, 0);
    // LUNA's ata_bd stack has no OPL xhdd device. Preserve the addressing
    // required by the map instead of treating an unsupported query as LBA28.
    settings->hddIsLBA48 = lba48 > 0 ||
        oplFragmentsNeedLba48(settings->frags, fragments);
  } else {
    settings->hddIsLBA48 = 0;
  }
  return 0;
}

// OPL's IOPRP replacement format is a ROMDIR header followed by aligned files.
static int patchIoprp(unsigned char **result, size_t *resultSize) {
  const OplPayload *base = &payloads[PAYLOAD_IOPRP];
  size_t capacity = base->size + payloads[PAYLOAD_CDVDMAN].size +
                    payloads[PAYLOAD_CDVDFSV].size +
                    payloads[PAYLOAD_EESYNC].size + 256;
  unsigned char *out = calloc(1, capacity);
  if (out == NULL)
    return -ENOMEM;
  size_t srcOffset = 0, dstOffset = 0;
  const OplRomdirEntry *source = (const OplRomdirEntry *)base->data;
  OplRomdirEntry *dest = (OplRomdirEntry *)out;
  size_t maxEntries = base->size / sizeof(*source);
  int terminated = 0;
  for (size_t i = 0; i < maxEntries; i++) {
    if (!source[i].name[0]) {
      terminated = 1;
      break;
    }
    const unsigned char *replacement = base->data +
                                       (srcOffset < base->size ? srcOffset : base->size);
    size_t size = source[i].fileSize;
    int isReplacement = 0;
    if (!memcmp(source[i].name, "CDVDMAN", 8)) {
      replacement = payloads[PAYLOAD_CDVDMAN].data;
      size = payloads[PAYLOAD_CDVDMAN].size;
      isReplacement = 1;
    } else if (!memcmp(source[i].name, "CDVDFSV", 8)) {
      replacement = payloads[PAYLOAD_CDVDFSV].data;
      size = payloads[PAYLOAD_CDVDFSV].size;
      isReplacement = 1;
    } else if (!memcmp(source[i].name, "EESYNC", 7)) {
      replacement = payloads[PAYLOAD_EESYNC].data;
      size = payloads[PAYLOAD_EESYNC].size;
      isReplacement = 1;
    }
    // OPL's 244-byte IOPRP template declares 248 bytes of ROMDIR/EXTINFO.
    // Its final four padding bytes are implicit zeroes in the embedded image.
    if (srcOffset > base->size + 15 ||
        srcOffset + source[i].fileSize > base->size + 15 ||
        dstOffset + size > capacity || size > UINT32_MAX) {
      free(out);
      return -EINVAL;
    }
    size_t copySize = isReplacement ? size : source[i].fileSize;
    if (!isReplacement && copySize > (srcOffset < base->size ? base->size - srcOffset : 0))
      copySize = srcOffset < base->size ? base->size - srcOffset : 0;
    memcpy(out + dstOffset, replacement, copySize);
    dest[i] = source[i];
    dest[i].fileSize = size;
    srcOffset += (source[i].fileSize + 15) & ~15u;
    dstOffset += (size + 15) & ~15u;
  }
  if (!terminated) {
    free(out);
    return -EINVAL;
  }
  *result = out;
  *resultSize = dstOffset;
  return 0;
}

static int validateCore(OplEeCoreConfig **config) {
  OplPayload *core = &payloads[PAYLOAD_CORE];
  if (core->size < sizeof(OplElfHeader))
    return -EINVAL;
  OplElfHeader *elf = (OplElfHeader *)core->data;
  if (memcmp(elf->ident, "\177ELF", 4) || elf->ident[4] != 1 ||
      elf->phentsize != sizeof(OplElfProgram) ||
      elf->phnum == 0 || elf->phnum > 16 ||
      elf->phoff + elf->phnum * sizeof(OplElfProgram) > core->size ||
      elf->entry < OPL_CORE_START || elf->entry >= OPL_CORE_LIMIT)
    return -EINVAL;
  OplElfProgram *segments = (OplElfProgram *)(core->data + elf->phoff);
  for (int i = 0; i < elf->phnum; i++) {
    if (segments[i].type != 1)
      continue;
    if (segments[i].offset + segments[i].filesz > core->size ||
        segments[i].memsz < segments[i].filesz ||
        segments[i].vaddr < OPL_CORE_START ||
        segments[i].vaddr + segments[i].memsz > OPL_CORE_LIMIT)
      return -EINVAL;
  }
  for (size_t i = 0; i + sizeof(OplEeCoreConfig) <= core->size; i += 4) {
    uint32_t *magic = (uint32_t *)(core->data + i);
    if (magic[0] == OPL_ATA_CORE_MAGIC_0 && magic[1] == OPL_ATA_CORE_MAGIC_1) {
      *config = (OplEeCoreConfig *)(core->data + i);
      return 0;
    }
  }
  return -EINVAL;
}

// These two kernel patterns and replacements are from OPL src/system.c.
static int locateKernelPatches(void **eeloadCopy, void **initUserMemory) {
  static const uint32_t eeloadPattern[] = {
      0x8FA30010, 0x0240302D, 0x8FA50014, 0x8C67000C, 0x18E00009};
  uint32_t *eeload = NULL, *memory = NULL;
  DI();
  ee_kmode_enter();
  for (uint32_t *p = (uint32_t *)0x80001000; p < (uint32_t *)0x80030000; p++) {
    if (!eeload && !memcmp(p, eeloadPattern, sizeof(eeloadPattern)))
      eeload = p;
    if (!memory && p[0] == 0x3c040008 &&
        (p[1] & 0xfc000000) == 0x0c000000 && p[2] == 0x34842000)
      memory = p;
  }
  ee_kmode_exit();
  EI();
  *eeloadCopy = eeload;
  *initUserMemory = memory;
  return eeload && memory ? 0 : -ENOTSUP;
}

static void patchKernel(void *entry, void *storageEnd, uint32_t *eeload, uint32_t *memory) {
  DI();
  ee_kmode_enter();
  eeload[1] = 0x3C120000 | ((uint32_t)entry >> 16);
  eeload[2] = 0x36520000 | ((uint32_t)entry & 0xffff);
  eeload[3] = 0x24070000;
  memory[0] = 0x3c040000 | ((uint32_t)storageEnd >> 16);
  memory[2] = 0x34840000 | ((uint32_t)storageEnd & 0xffff);
  ee_kmode_exit();
  EI();
}

static void prepareOplGsm(const LunaGameOptions *options, OplEeCoreConfig *config) {
  if (options->oplVideoMode <= 0 ||
      options->oplVideoMode >= LUNA_OPL_VIDEO_MODE_COUNT)
    return; // Missing, Off, or invalid metadata must never enable GSM.
  const LunaOplGsmPreset *preset = &lunaOplGsmPresets[options->oplVideoMode - 1];
#ifdef _DTL_T10000
  if (preset->mode == GS_MODE_DTV_576P)
    preset = &lunaOplGsmPresets[2]; // Match OPL's TOOL fallback to PAL.
#endif
  OplGsmConfig *gsm = &config->GsmConfig;
  gsm->interlace = preset->interlace;
  gsm->mode = preset->mode;
  gsm->ffmd = preset->ffmd;
  gsm->display = preset->display;
  gsm->syncv = preset->syncv;
  gsm->smode2 = (preset->ffmd << 1) | preset->interlace;
  gsm->FIELD_fix = options->oplFieldFlip;
  // Match OPL's BIOS checks for 576p support and GS display offsets.
  char romver[16] = {0};
  int fd = open("rom0:ROMVER", O_RDONLY);
  if (fd >= 0) {
    int length = read(fd, romver, sizeof(romver) - 1);
    close(fd);
    if (length >= 14) {
      char version[5];
      memcpy(version, romver, 4);
      version[4] = '\0';
      gsm->k576P_fix = strtoul(version, NULL, 10) < 210;
      gsm->kGsDxDyOffsetSupported = strtoul(romver + 6, NULL, 10) > 20010608;
    }
  }
  config->EnableGSMOp = 1;
}

// The current frontend prepares raw PS2RD pairs for either core.
static int decodeCheats(const char *payload, u32 *words, size_t *bytes) {
  *bytes = 0;
  if (payload == NULL)
    return 0;
  size_t length = strlen(payload);
  if (length < 18 || strncmp(payload, "1:", 2) ||
      (length - 2) % 16 || length >= LUNA_CHEAT_PAYLOAD_MAX)
    return -EINVAL;
  int hooks = 0, codes = 0, nextHook = 1;
  size_t count = (length - 2) / 8;
  for (size_t i = 0; i < count; i++) {
    char hex[9];
    memcpy(hex, payload + 2 + i * 8, 8);
    hex[8] = '\0';
    for (int digit = 0; digit < 8; digit++)
      if (!isxdigit((unsigned char)hex[digit]))
        return -EINVAL;
    words[i] = strtoul(hex, NULL, 16);
    if (i & 1) {
      u32 address = words[i - 1];
      if ((address & 0xfe000000u) == 0x90000000u && nextHook)
        hooks++;
      else
        codes++;
      nextHook = (address & 0xf0000000u) != 0x40000000u &&
                 (address & 0xf0000000u) != 0x30000000u;
    }
  }
  if (!hooks || hooks > LUNA_CHEAT_MAX_HOOKS || codes > LUNA_CHEAT_MAX_CODES)
    return -EINVAL;
  words[count] = words[count + 1] = 0;
  *bytes = (count + 2) * sizeof(*words);
  return 0;
}

int launchOplTitle(Target *target, ArgumentList *arguments, const char *cheatPayload,
                 LaunchProgressCallback progress, void *userdata) {
  const LunaOplDevice *device = lunaOplDevice(target->device->mode);
  if (device == NULL)
    return -ENODEV;
  u32 cheatWords[2 * (LUNA_CHEAT_MAX_HOOKS + LUNA_CHEAT_MAX_CODES + 1)];
  size_t cheatBytes;
  int result = decodeCheats(cheatPayload, cheatWords, &cheatBytes);
  if (result)
    return result;
  LunaGameOptions options;
  lunaGameOptionsRead(&options, arguments);
  uint8_t compat = options.oplCompat;
  int logo = options.ps2Logo;
  int needsVmc = oplNeedsVmc(arguments);
  if (needsVmc < 0) return needsVmc;
  result = loadPayloads(device, needsVmc);
  if (!result)
    result = prepareDisc(target, compat, device, &logo);
  OplEeCoreConfig *config = NULL;
  if (!result)
    result = validateCore(&config);
  int activeCards = 0;
  if (!result && needsVmc) {
    activeCards = oplPrepareVmcs(target, arguments, device,
        payloads[PAYLOAD_VMC].data, payloads[PAYLOAD_VMC].size,
        discSettings, remoteSettings, vmcFds);
    if (activeCards < 0) result = activeCards;
  }
  if (result) {
    freePayloads();
    return result;
  }
  unsigned char *ioprp = NULL;
  size_t ioprpSize = 0;
  result = patchIoprp(&ioprp, &ioprpSize);
  if (result) {
    freePayloads();
    return result;
  }

  if (progress)
    progress(LAUNCH_STAGE_SYNCING, userdata);
  (void)updateLastLaunchedTitle(target->device, target->fullPath);
  if (target->device->sync)
    target->device->sync();

  OplModuleTable *table = (OplModuleTable *)OPL_STORAGE_START;
  OplModule *modules = (OplModule *)(OPL_STORAGE_START + sizeof(*table));
  int ids[8] = {1, 2, 3, 4};
  const unsigned char *data[8] = {payloads[PAYLOAD_UDNL].data, ioprp,
                                 payloads[PAYLOAD_IMGDRV].data,
                                 payloads[PAYLOAD_RESETSPU].data};
  size_t sizes[8] = {payloads[PAYLOAD_UDNL].size, ioprpSize,
                          payloads[PAYLOAD_IMGDRV].size,
                          payloads[PAYLOAD_RESETSPU].size};
  int moduleCount = 4;
  for (int i = 0; i < 3 && device->modules[i]; i++) {
    ids[moduleCount] = device->moduleIds[i];
    data[moduleCount] = payloads[PAYLOAD_EXTRA0 + i].data;
    sizes[moduleCount++] = payloads[PAYLOAD_EXTRA0 + i].size;
  }
  if (activeCards) {
    ids[moduleCount] = 13; // OPL_MODULE_ID_MCEMU
    data[moduleCount] = payloads[PAYLOAD_VMC].data;
    sizes[moduleCount++] = payloads[PAYLOAD_VMC].size;
  }
  uintptr_t cursor = ((uintptr_t)(modules + moduleCount) + 15) & ~15u;
  uintptr_t moduleAddresses[8];
  for (int i = 0; i < moduleCount; i++) {
    if (cursor + sizes[i] >= OPL_STORAGE_LIMIT) {
      free(ioprp);
      freePayloads();
      return -EFBIG;
    }
    moduleAddresses[i] = cursor;
    cursor += (sizes[i] + 15) & ~15u;
  }
  uintptr_t cheatAddress = cursor;
  cursor += cheatBytes;
  uintptr_t storageEndAddress = (cursor + 63) & ~63u;
  if (storageEndAddress > OPL_STORAGE_LIMIT) {
    free(ioprp);
    freePayloads();
    return -EFBIG;
  }
  void *storageEnd = (void *)storageEndAddress;

  OplElfHeader *elf = (OplElfHeader *)payloads[PAYLOAD_CORE].data;
  memset(config, 0, sizeof(*config));
  config->magic[0] = OPL_ATA_CORE_MAGIC_0;
  config->magic[1] = OPL_ATA_CORE_MAGIC_1;
  strcpy(config->GameModeDesc, device->gameMode);
  if (target->device->mode == MODE_UDPFS)
    strlcpy(config->g_ps2_ip, LAUNCHER_OPTIONS.udpfsIp[0] ?
            LAUNCHER_OPTIONS.udpfsIp : "192.168.1.10", sizeof(config->g_ps2_ip));
  // The HDD return target uses the console's browser boot chain, which
  // routes the held START button back into LUNA. Other configured targets
  // are launcher ELFs that OPL can load directly after IGR.
  const char *returnPath = lunaIgrReturnPath();
  if (returnPath[0] == '\0' || strcmp(returnPath, "hdd") == 0)
    strcpy(config->ExitPath, "Browser");
  else if (strlen(returnPath) < sizeof(config->ExitPath))
    strcpy(config->ExitPath, returnPath);
  else {
    free(ioprp);
    freePayloads();
    return -ENAMETOOLONG;
  }
  strlcpy(config->GameID, target->id, sizeof(config->GameID));
  // Leave controller IGR configurable, but always hand a physical power press
  // to CDVDMAN's IOP shutdown thread, even before a game opens its pad.
  config->_CompatMask = compat | OPL_COMPAT_IOP_POFF;
  config->ModStorageStart = table;
  config->ModStorageEnd = storageEnd;
  config->gCheatList = cheatBytes ? (u32 *)cheatAddress : NULL;
  GetOsdConfigParam(&config->CustomOSDConfigParam);
  prepareOplGsm(&options, config);

  result = locateKernelPatches(&config->eeloadCopy, &config->initUserMemory);
  if (result) {
    free(ioprp);
    freePayloads();
    return result;
  }

  // Commit the handoff only after all checks that can fall back to Neutrino.
  // Preserve LUNA's libkernel region above OPL_CLEAR_END during installation.
  int replayError = quickPlayExport(target);
  ambientStop();
  // All runtime files are in RAM. Never fall through to Neutrino after an
  // attempted switch, and leave the kernel untouched until it succeeds.
  if (STORAGE_SETTINGS.mmceMode == MMCE_SHARED) {
    if (replayError) mmceLaunchError("Could not write RePlay to the Boot Card.");
    if (compat & OPL_COMPAT_DISABLE_IGR) mmceLaunchError("Shared requires IGR.");
    mmceMountShared();
    config->_CompatMask |= 1u << OPL_COMPAT_MMCE_SHIFT;
  } else {
    config->_CompatMask |= mmceMountVMC(target->id, !(compat & OPL_COMPAT_DISABLE_IGR)) << OPL_COMPAT_MMCE_SHIFT;
  }
  patchKernel((void *)elf->entry, storageEnd, config->eeloadCopy, config->initUserMemory);
  memset((void *)OPL_CORE_START, 0, OPL_CLEAR_END - OPL_CORE_START);
  for (int i = 0; i < moduleCount; i++) {
    memcpy((void *)moduleAddresses[i], data[i], sizes[i]);
    modules[i].ptr = (void *)moduleAddresses[i];
    modules[i].info = OPL_MODULE_INFO(ids[i], sizes[i]);
  }
  table->modules = modules;
  table->count = moduleCount;
  if (cheatBytes)
    memcpy((void *)cheatAddress, cheatWords, cheatBytes);
  free(ioprp);

  OplElfProgram *segments = (OplElfProgram *)(payloads[PAYLOAD_CORE].data + elf->phoff);
  for (int i = 0; i < elf->phnum; i++) {
    if (segments[i].type != 1)
      continue;
    memcpy((void *)segments[i].vaddr,
           payloads[PAYLOAD_CORE].data + segments[i].offset,
           segments[i].filesz);
    if (segments[i].memsz > segments[i].filesz)
      memset((void *)(segments[i].vaddr + segments[i].filesz), 0,
             segments[i].memsz - segments[i].filesz);
  }
  char bootPath[32];
  snprintf(bootPath, sizeof(bootPath), "cdrom0:\\%s;1", target->id);
  char *argv[2];
  int argc = 0;
  if (logo)
    argv[argc++] = "rom0:PS2LOGO";
  argv[argc++] = bootPath;
  if (progress)
    progress(LAUNCH_STAGE_STARTING, userdata);
  FlushCache(WRITEBACK_DCACHE);
  FlushCache(INVALIDATE_ICACHE);
  fileXioExit();
  SifExitRpc();
  ExecPS2((void *)elf->entry, NULL, argc, argv);
  __builtin_trap();
}
