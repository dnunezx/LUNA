// Storage browser, VMC manager, and the library's Start menu.
#include "ui/file_manager.h"
#include "ui/ring_menu.h"
#include "ui/cube_menu.h"
#include "ui/menu_text.h"
#include "ui/display_menu.h"
#include "ui/appearance_menu.h"
#include "ui/appearance.h"
#include "ui/file_browser.h"
#include "ui/file_operations.h"
#include "ui/worker_lifecycle.h"
#include "ui/text_file.h"
#include "homebrew_launch.h"
#include "igr_return.h"
#include "neutrino.h"
#include "apps.h"
#include "ui/animation.h"
#include "vmc_create.h"
#include "vmc_storage.h"
#include "save_manager.h"
#include "ui/game_options.h"
#include "ui/space_flight.h"
#include "ui/neo.h"
#include <strings.h>
#include "devices/devices.h"
#include "devices/init.h"
#include "storage.h"
#include "ui/graphics.h"
#include "ui/language.h"
#include "ui/pad.h"
#include "ui/view_internal.h"
#include <dirent.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <hdd-ioctl.h>
#include <kernel.h>
#include <libpad.h>
#include <libmc.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>

#define BROWSER_MAX_ROOTS (MAX_DEVICES + 3)
#define BROWSER_MAX_ENTRIES 512
#define COPY_MAX_QUEUE 128
#define COPY_BUFFER_SIZE 32768
#define COPY_MAX_DEPTH 16
#define FILE_MANAGER_GLASS_MARGIN 8
#define FILE_MANAGER_NAME_MAX 255
static void addAppShortcut(const char *path,char *status,size_t size);

#define PROMPT_TEXT(text) ((PromptBar){text, NULL, 0})
#define PROMPT_ONE(icon, label) \
  ((PromptBar){NULL, (ButtonPrompt[]){{icon, label}}, 1})
#define PROMPT_TWO(icon1, label1, icon2, label2) \
  ((PromptBar){NULL, (ButtonPrompt[]){{icon1, label1}, {icon2, label2}}, 2})
#define PROMPT_NOTE(text, icon, label) \
  ((PromptBar){text, (ButtonPrompt[]){{icon, label}}, 1})

typedef struct {
  char path[PATH_MAX + 1];
  char label[64];
} BrowserRoot;

typedef struct {
  char *path;
  int isDirectory;
  uint64_t measuredBytes;
} CopyItem;

typedef struct {
  CopyItem items[COPY_MAX_QUEUE];
  int count;
} CopyQueue;

typedef struct {
  int paneTop, listTop, listBottom, paneBottom, summaryTop;
  int rowStep, visible;
} FileManagerLayout;

static FileManagerLayout fileManagerLayout(void) {
  int line = getFontLineHeight();
  FileManagerLayout layout = {0};
  layout.paneTop = 48;
  layout.listTop = layout.paneTop + 2 * line + 12;
  layout.summaryTop = gsGlobal->Height - footerHeight - line - 10;
  layout.paneBottom = layout.summaryTop - 6;
  layout.listBottom = layout.paneBottom - 4;
  layout.rowStep = line + 6;
  int available=layout.listBottom-layout.listTop-line;
  layout.visible=uiMenuPanelRows(1+available/layout.rowStep);
  if(layout.visible>1)layout.rowStep=(available/(layout.visible-1))&~1;
  return layout;
}

typedef struct {
  int selected,first;
  int initialized,held,frames,repeated;
  LunaCubePageFocus pageFocus;
} BrowserSelector;

static void fileMenuResume(BrowserSelector *selector) {
  selector->held=pollInput();
  selector->initialized=1;
  selector->frames=selector->repeated=0;
}

static int fileMenuInput(BrowserSelector *selector) {
  if(!selector->initialized)fileMenuResume(selector);
  int held=pollInput(),pressed=held&~selector->held;
  selector->held=held;
  selector->repeated=uiMenuRepeatInput(held,pressed,&selector->frames,
                                      gsGlobal->Mode==GS_MODE_PAL?50:60);
  return pressed|selector->repeated;
}

static int fileMenuMove(int selected,int count,int delta) {
  selected+=delta;
  if(selected<0 || count<=0)return 0;
  return selected<count?selected:count-1;
}

static void fileMenuFocus(BrowserSelector *selector,int selected,int left,int top,
                          int right,const char *text) {
  int width=uiMenuInkWidth(text,right-left);
  uiMenuRowFocusRepeat(&selector->pageFocus.menuFocus,selected,selector->repeated,
                       left,top,width,getFontLineHeight(),1);
}

static void fileMenuClip(int left,int top,int right,int bottom) {
  gsKit_set_scissor(gsGlobal,GS_SETREG_SCISSOR(left,right-1,top,bottom-1));
}

static void fileMenuUnclip(void) {
  fileMenuClip(0,0,gsGlobal->Width,gsGlobal->Height);
}

static void fileMenuHeading(int left,int top,int right,const char *text) {
  int width=uiMenuInkWidth(text,right-left);
  uiMenuInkDraw(left+(right-left-width)/2,top,right,6,text,0,LUNA_INK_HEADING,1);
}

// Match the pane's bounded directory history. Retain the parent window
// until the incremental scan has restored the selected name after sorting.
typedef struct {
  BrowserSelector list;
  int roots,parents[BROWSER_HISTORY_MAX],restore;
  int markFirst, markCount;
  unsigned markBits;
} FileMenuWindow;

static void fileMenuSwitch(FileMenuWindow *window,int first) {
  window->list=(BrowserSelector){.selected=-1,.first=first};
  window->markCount=0;
  window->restore=first;
  fileMenuResume(&window->list);
}

static int fileMenuStep(FileMenuWindow *window,BrowserPane *pane) {
  int changed=browserPaneStep(pane);
  if(changed)window->markCount=0;
  if(window->restore && !pane->scanning) {
    window->list.first=window->restore;
    window->list.pageFocus.menuFocus=(LunaMenuFocus){0};
    window->restore=0;
  }
  return changed;
}

static void fileMenuRoots(FileMenuWindow *window,BrowserPane *pane) {
  browserPaneDestroy(pane);
  pane->root=-1;
  fileMenuSwitch(window,window->roots);
  window->restore=0;
}

static int fileMenuOpen(FileMenuWindow *window,BrowserPane *pane,const BrowserRoot *roots) {
  int root=pane->rootSelected;
  if(!browserPaneOpen(pane,roots[root].path))return 0;
  pane->root=root;
  window->roots=window->list.first;
  fileMenuSwitch(window,0);
  return 1;
}

static int fileMenuEnter(FileMenuWindow *window,BrowserPane *pane,const char *name) {
  int depth=pane->historyCount;
  if(!browserPaneEnter(pane,name))return 0;
  if(depth==BROWSER_HISTORY_MAX)
    memmove(window->parents,window->parents+1,(depth-1)*sizeof(*window->parents));
  window->parents[pane->historyCount-1]=window->list.first;
  fileMenuSwitch(window,0);
  return 1;
}

static int fileMenuUp(FileMenuWindow *window,BrowserPane *pane,const char *root) {
  int depth=pane->historyCount;
  if(!browserPaneUp(pane,root))return 0;
  fileMenuSwitch(window,depth?window->parents[depth-1]:0);
  return 1;
}

// Modal surfaces reuse the live browser without flipping the frame underneath.
// The scene exists only while the File Explorer owns these objects.
static struct {
  const BrowserRoot *roots;
  int rootCount;
  const BrowserPane *browser;
  const CopyQueue *queue;
  const int *trayCollapsed;
  const int *move;
  FileMenuWindow window;
} fileManagerScene;
static MenuPromptTransition fileFooterTransitions[5];

static void drawFileManagerContents(const BrowserRoot *roots, int rootCount,
    const BrowserPane *browser, const CopyQueue *queue, int trayCollapsed,
    const char *status, PromptBar footer, int progressPercent);
static void fileManagerFitText(const char *text, int width,
    char *out, size_t capacity, int tail);

static void (*browserBackdrop)(void *);
static void *browserBackdropContext;
static const char *browserPageSection;
void uiFileManagerSetPageSection(const char *sectionTitle) {
  browserPageSection=sectionTitle;
}
void uiFileManagerSetBackdrop(void (*draw)(void *), void *context) {
  browserBackdrop=draw;
  browserBackdropContext=context;
}

static void drawBrowserSheetBackground(void) {
  int width = gsGlobal->Width;
  int height = gsGlobal->Height;
  if (browserBackdrop) {
    browserBackdrop(browserBackdropContext);
    gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
    gsKit_set_primalpha(gsGlobal,GS_SETREG_ALPHA(0,1,0,1,0),0);
    gsKit_prim_sprite(gsGlobal,0,0,width,height,0,GS_SETREG_RGBA(0,0,0,64));
  } else {
    gsGlobal->PrimAlphaEnable = GS_SETTING_OFF;
    gsKit_set_test(gsGlobal, GS_ATEST_OFF);
    gsKit_prim_sprite(gsGlobal, 0, 0, width, height, 0,
                      GS_SETREG_RGBA(0x04, 0x0A, 0x18, 0x80));
    gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
    gsKit_set_test(gsGlobal, GS_ATEST_ON);
    drawSharedLibraryBackground(uiNowMs());
  }
  gsKit_prim_sprite(gsGlobal, 0, 0, width, height, 0,
                    glassPresetColor(0x02, 0x07, 0x16, 0x38));
}

static void drawBrowserSheet(int fileManager) {
  int margin = fileManager ? FILE_MANAGER_GLASS_MARGIN : 30;
  drawBrowserSheetBackground();
  uiCubePanelGlassDraw(margin, fileManager ? FILE_MANAGER_GLASS_MARGIN : 78,
                       gsGlobal->Width - margin,
                       fileManager ? gsGlobal->Height - FILE_MANAGER_GLASS_MARGIN
                                   : gsGlobal->Height - footerHeight + 3, 2, 0x54);
}

static void presentBrowserFrame(void) {
  gsKit_set_test(gsGlobal, GS_ZTEST_ON);
  gsKit_queue_exec(gsGlobal);
  gsKit_finish();
  gsKit_sync_flip(gsGlobal);
  usleep(1000);
}

static void drawFileManagerModal(int left, int top, int right, int bottom,
                                 const char *title) {
  if (fileManagerScene.browser)
    drawFileManagerContents(fileManagerScene.roots, fileManagerScene.rootCount,
        fileManagerScene.browser, fileManagerScene.queue,
        *fileManagerScene.trayCollapsed, "", (PromptBar){0}, -1);
  else {
    gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
    drawBrowserSheet(1);
  }
  gsKit_prim_sprite(gsGlobal, 0, 0, gsGlobal->Width, gsGlobal->Height, 10,
                    GS_SETREG_RGBA(0x00, 0x03, 0x0A, 0x48));
  gsKit_prim_sprite(gsGlobal, left + 5, top + 6, right + 5, bottom + 6, 11,
                    GS_SETREG_RGBA(0, 0, 0, 0x50));
  uiCubePanelGlassDraw(left, top, right, bottom, 12, 0x7C);
  uint64_t edge = glassPresetColor(0x89, 0xAE, 0xC6, 0x40);
  int line = getFontLineHeight();
  uiMenuInkDraw(left+14,top+10,right-14,14,title,0,LUNA_INK_HEADING,1);
  gsKit_prim_sprite(gsGlobal, left + 12, top + line + 19,
                    right - 12, top + line + 20, 13, edge);
}

static void drawFileManagerModalHelp(int left, int right, int bottom,
                                     PromptBar help) {
  int line = getFontLineHeight();
  drawMenuPromptBar(&fileFooterTransitions[2],left + 14, bottom - line - 12, right - 14, bottom - 8, 14,
                    FooterTextColor, help,1);
}

static void drawFileManagerWrapped(const char *text, int left, int top,
                                   int right, int rows, uint64_t color) {
  int line = getFontLineHeight();
  for (int row = 0; row < rows && *text; row++) {
    char fitted[PATH_MAX + 160];
    if (row == rows - 1) {
      fileManagerFitText(text, right - left, fitted, sizeof(fitted), 0);
    } else {
      size_t length = strlen(text), end = 0, word = 0;
      while (end < length && end + 4 < sizeof(fitted)) {
        size_t next = end + 1;
        while (next < length && ((unsigned char)text[next] & 0xC0) == 0x80) next++;
        memcpy(fitted, text, next); fitted[next] = '\0';
        if ((int)getLineWidth(fitted) > right - left) break;
        if (text[end] == ' ') word = end;
        end = next;
      }
      if (end < length && word) end = word;
      if (!end) return;
      memcpy(fitted, text, end); fitted[end] = '\0';
      text += end;
      while (*text == ' ') text++;
    }
    drawTextWindow(left, top + row * line, right, top + (row + 1) * line,
                   14, color, ALIGN_LEFT, fitted);
  }
}

typedef struct {
  int (*row)(int, char *, size_t, char *, size_t, void *);
  void *context;
  char name[PATH_MAX + 3], detail[96];
} BrowserPageRows;

static const char *browserPageLabel(void *context,int index) {
  BrowserPageRows *rows=context;
  rows->name[0]=rows->detail[0]=0;
  if(!rows->row(index,rows->name,sizeof(rows->name),rows->detail,sizeof(rows->detail),rows->context))
    rows->name[0]=rows->detail[0]=0;
  return rows->name;
}

static const char *browserPageValue(void *context,int index) {
  BrowserPageRows *rows=context;
  browserPageLabel(context,index);
  return rows->detail;
}

static void drawBrowserPageFooter(PromptBar footer) {
  ButtonPrompt prompts[MENU_PROMPT_MAX];
  int count=footer.count<MENU_PROMPT_MAX?footer.count:MENU_PROMPT_MAX;
  for(int i=0;i<count;i++) {
    prompts[i]=footer.items[i];
    if(prompts[i].icon==ICON_TRIANGLE && !strcmp(prompts[i].label,lunaText("Back")))
      prompts[i].icon=ICON_CIRCLE;
  }
  footer.items=prompts;footer.count=count;
  drawMenuPromptBar(&fileFooterTransitions[0],20,gsGlobal->Height-footerHeight+8,
      gsGlobal->Width-20,gsGlobal->Height,8,FooterTextColor,footer,1);
}

static void drawBrowserFrameSelected(const char *heading, const char *path,
                             const char *status, PromptBar footer,
                             int count, int selected,
                             int (*row)(int, char *, size_t, char *, size_t,
                                        void *), void *context,
                             BrowserSelector *selector) {
  BrowserSelector local={.selected=-1};
  if(!selector)selector=&local;
  else if(!selector->initialized)fileMenuResume(selector);
  if(selector->selected<0 || count<=0)
    selector->pageFocus=(LunaCubePageFocus){.selected=-1};
  selector->selected=selected;
  selector->pageFocus.repeated=selector->repeated;
  BrowserPageRows rows={.row=row,.context=context};
  if(browserPageSection) {
    LunaCubePage page={.title=heading,.subtitle=path,.sectionTitle=browserPageSection,
        .count=count,.label=browserPageLabel,.value=browserPageValue,
        .context=&rows,.status=status,.libraryFooter=1,.browserLayout=1,.firstRow=&selector->first};
    uiCubeHubPageDraw(&page,selected,&selector->pageFocus);
    drawBrowserPageFooter(footer);
    presentBrowserFrame();
    return;
  }
  int left = keepoutArea + 30;
  int right = gsGlobal->Width - left;
  int lineHeight = getFontLineHeight();
  int rowStep = lineHeight + lineHeight / 3;
  int listTop = 112;
  int listBottom = gsGlobal->Height - footerHeight - lineHeight;
  int visible = uiMenuPanelRows(1 + (listBottom - listTop - lineHeight) / rowStep);
  int first = uiMenuFirstRow(selector->first,visible,selected,count);
  selector->first=first;
  int rowRight = right - (count > visible ? 14 : 0);
  int detailWidth=0;
  for(int index=first;index<count&&index<first+visible;index++) {
    const char *detail=browserPageValue(&rows,index);
    if(detail[0]) {
      int width=uiMenuInkWidth(detail,rowRight-left)+14;
      if(width>detailWidth)detailWidth=width;
    }
  }
  if(detailWidth>(rowRight-left-36)/2)detailWidth=(rowRight-left-36)/2;
  gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
  drawBrowserSheet(0);
  fileMenuHeading(left,headerHeight-lineHeight,right,heading);
  char trail[PATH_MAX+8];
  fileManagerFitText(path?path:"",right-left-16,trail,sizeof(trail),1);
  drawTextWindow(left + 8, 82, right - 8, 82 + lineHeight,
                 0, FontMainColor, ALIGN_LEFT, trail);
  int nameRight=rowRight-detailWidth-10;
  uiListScrollbarDraw(&selector->pageFocus.scrollbar,right-6,listTop,listTop+visible*rowStep,
                      count,first,visible,6,1);
  if(selected>=0 && selected<count) {
    fileMenuClip(left,82+lineHeight,rowRight,listBottom);
    fileMenuFocus(selector,selected,left+18,listTop+(selected-first)*rowStep,
                  nameRight,browserPageLabel(&rows,selected));
    fileMenuUnclip();
  }
  for (int index = first; index < count && index < first + visible; index++) {
    int y=listTop+(index-first)*rowStep;
    const char *name=browserPageLabel(&rows,index);
    uiMenuInkDraw(left+18,y,nameRight,7,name,0,LUNA_INK_LABEL,1);
    if(rows.detail[0])
      uiMenuInkDraw(rowRight-detailWidth,y,rowRight-12,7,rows.detail,1,LUNA_INK_LABEL,1);
  }
  if (count == 0 && row)
    drawTextWindow(left + 18, listTop, right, listTop + lineHeight,
                   0, HeaderTextColor, ALIGN_LEFT, lunaText("Nothing to show"));
  drawTextWindow(left + 18, listBottom, right, gsGlobal->Height - footerHeight,
                 0, HeaderTextColor, ALIGN_LEFT, status);
  drawMenuPromptBar(&fileFooterTransitions[0],left + 18, gsGlobal->Height - footerHeight, right,
                    gsGlobal->Height, 0, FooterTextColor, footer,1);
  presentBrowserFrame();
}

static int rootRow(int index, char *name, size_t nameSize,
                   char *detail, size_t detailSize, void *context) {
  BrowserRoot *roots = context;
  snprintf(name, nameSize, "%s", roots[index].label);
  snprintf(detail, detailSize, "%s", roots[index].path);
  return 1;
}

static int fileRow(int index, char *name, size_t nameSize,
                   char *detail, size_t detailSize, void *context) {
  BrowserEntry *entries = context;
  BrowserEntry *entry = &entries[index];
  snprintf(name, nameSize, "%s%s", entry->name,
           entry->isDirectory ? "/" : "");
  if (entry->isDirectory)
    snprintf(detail, detailSize, lunaText("Folder"));
  else if (entry->hasSize)
    snprintf(detail, detailSize, "%llu KB",
             (unsigned long long)((entry->size + 1023) / 1024));
  else
    detail[0] = '\0';
  return 1;
}

static int addRoot(BrowserRoot *roots, int count, const char *path,
                   const char *label) {
  DIR *directory;
  if (count >= BROWSER_MAX_ROOTS || strlen(path) > PATH_MAX)
    return count;
  directory = opendir(path);
  if (directory == NULL)
    return count;
  closedir(directory);
  snprintf(roots[count].path, sizeof(roots[count].path), "%s", path);
  snprintf(roots[count].label, sizeof(roots[count].label), "%s", label);
  return count + 1;
}

static int collectDeviceRoots(BrowserRoot *roots,const LunaAppDiscovery *discovery) {
  int count = 0;
  for (int index = 0; index < MAX_DEVICES; index++) {
    struct DeviceMapEntry *device = &deviceModeMap[index];
    const char *kind;
    char label[64];
    if (discovery && discovery->cancelled)
      return count;
    if (device->mode == MODE_NONE || device->mountpoint == NULL)
      break;
    if (!(STORAGE_SETTINGS.enabled & device->mode) || (discovery && device->mode == MODE_MMCE))
      continue;
    if (device->mode == MODE_HDL) {
      // hdd0: lists APA partitions, not ordinary files. The mounted PFS
      // metadata partition is the safe directory view for this backend.
      if (device->metadev != NULL && device->metadev->mountpoint != NULL)
        count = addRoot(roots, count, device->metadev->mountpoint,
                        lunaText("APA metadata"));
      continue;
    }
    switch (device->mode) {
    case MODE_ATA: kind = "ATA HDD"; break;
    case MODE_USB: kind = "USB"; break;
    case MODE_MX4SIO: kind = "MX4SIO"; break;
    case MODE_ILINK: kind = "iLink"; break;
    case MODE_MMCE: kind = "MMCE"; break;
    case MODE_UDPFS: kind = lunaText("Network"); break;
    default: kind = lunaText("Storage"); break;
    }
    snprintf(label, sizeof(label), "%s", kind);
    count = addRoot(roots, count, device->mountpoint, label);
  }
  if (!discovery || !discovery->cancelled)
    count = addRoot(roots, count, "mc0:/", lunaText("Memory card 1"));
  if (!discovery || !discovery->cancelled)
    count = addRoot(roots, count, "mc1:/", lunaText("Memory card 2"));
#ifdef LUNA_EMULATOR_BUILD
  if (!discovery || !discovery->cancelled)
    count = addRoot(roots, count, "host:/", lunaText("Emulator host"));
#endif
  return count;
}

static int collectRoots(BrowserRoot *roots) {
  return collectDeviceRoots(roots,NULL);
}

static void clearEntries(BrowserEntry *entries, int count) {
  for (int index = 0; index < count; index++) {
    free(entries[index].name);
    entries[index].name = NULL;
  }
}

static int entryCompare(const void *left, const void *right) {
  const BrowserEntry *a = left;
  const BrowserEntry *b = right;
  if (a->isDirectory != b->isDirectory)
    return b->isDirectory - a->isDirectory;
  return strcmp(a->name, b->name);
}

static int joinPath(char *destination, size_t capacity,
                    const char *directory, const char *name) {
  size_t length = strlen(directory);
  int written = snprintf(destination, capacity, "%s%s%s", directory,
                         length > 0 && directory[length - 1] == '/' ? "" : "/",
                         name);
  return written >= 0 && (size_t)written < capacity;
}

// VMC pickers update their path before opening a folder. Never leave rows
// from the previous path selectable after an open or read error.
static int loadDirectory(const char *path, BrowserEntry *entries,
                         int *count, int *truncated) {
  clearEntries(entries, *count);
  *count = 0;
  *truncated = 0;
  DIR *directory = opendir(path);
  if (directory == NULL)
    return 0;
  for (;;) {
    errno = 0;
    struct dirent *item = readdir(directory);
    if (!item) {
      if (!errno) break;
      clearEntries(entries, *count);
      *count = 0;
      closedir(directory);
      return 0;
    }
    char child[LUNA_VMC_PATH];
    struct stat info;
    BrowserEntry *entry;
    if (!item->d_name[0] || !strcmp(item->d_name, ".") || !strcmp(item->d_name, "..") ||
        strpbrk(item->d_name, "/\\:"))
      continue;
    if (*count == BROWSER_MAX_ENTRIES) {
      *truncated = 1;
      break;
    }
    entry = &entries[*count];
    entry->name = strdup(item->d_name);
    if (entry->name == NULL) {
      *truncated = 1;
      break;
    }
    entry->isDirectory = item->d_type == DT_DIR;
    entry->hasSize = joinPath(child, sizeof(child), path, item->d_name) && stat(child, &info) == 0;
    if (entry->hasSize) {
      entry->isDirectory = entry->isDirectory || S_ISDIR(info.st_mode);
      entry->size = (uint64_t)info.st_size;
    } else {
      entry->size = 0;
    }
    (*count)++;
  }
  closedir(directory);
  qsort(entries, *count, sizeof(entries[0]), entryCompare);
  return 1;
}

static int queueFind(const CopyQueue *queue, const char *path) {
  for (int index = 0; index < queue->count; index++)
    if (!strcmp(queue->items[index].path, path))
      return index;
  return -1;
}

// Only visible rows need marks. A window switch, listing change or tray
// mutation clears markCount. Moving the highlight within a page is free.
static unsigned fileManagerRowMarks(FileMenuWindow *window, const BrowserPane *pane,
                                    const CopyQueue *queue, int first, int visible) {
  if (!queue->count || first >= pane->visibleCount) return 0;
  int count = pane->visibleCount - first;
  if (count > visible) count = visible;
  if (window->markCount != count || window->markFirst != first) {
    unsigned bits = 0;
    for (int row = 0; row < count; row++) {
      const BrowserEntry *entry = browserPaneEntry(pane, first + row);
      char path[PATH_MAX + 1];
      if (joinPath(path, sizeof(path), pane->path, entry->name) && queueFind(queue, path) >= 0)
        bits |= 1u << row;
    }
    window->markBits = bits;
    window->markFirst = first;
    window->markCount = count;
  }
  return window->markBits;
}

static void queueRemove(CopyQueue *queue, int index) {
  free(queue->items[index].path);
  for (int next = index + 1; next < queue->count; next++)
    queue->items[next - 1] = queue->items[next];
  queue->count--;
  fileManagerScene.window.markCount = 0;
}

static void queueClear(CopyQueue *queue) {
  while (queue->count > 0)
    queueRemove(queue, queue->count - 1);
}

static int pathWithin(const char *path, const char *folder) {
  size_t length = strlen(folder);
  while (length > 0 && folder[length - 1] == '/') length--;
  return !strncmp(path, folder, length) &&
         (path[length] == '\0' || path[length] == '/');
}

static int destinationContainsSource(const CopyQueue *queue, const char *destination) {
  size_t length = strlen(destination);
  // The incoming name can differ in case from the existing entry on FAT.
  int foldCase = !strncmp(destination, "mass", 4) || !strncmp(destination, "mmce", 4);
  for (int i = 0; i < queue->count; i++) {
    const char *source = queue->items[i].path;
    int match = foldCase ? !strncasecmp(source, destination, length)
                         : !strncmp(source, destination, length);
    if (match && (source[length] == '\0' || source[length] == '/'))
      return 1;
  }
  return 0;
}

static void fileMenuAction(int left,int y,int right,const char *name,int destructive) {
  if(destructive)uiCubeMenuTextDraw(left,y,right,14,ErrorTextColor,name,0);
  else uiMenuInkDraw(left,y,right,14,name,0,LUNA_INK_LABEL,1);
}

typedef struct {
  BrowserSelector list;
  int destructiveFrom; // First destructive row, or -1 for ordinary lists.
} FileModal;

static void drawFileManagerList(const char *title, const char *subtitle,
    const char *notice, int count, int selected, FileModal *modal,
    int (*row)(int, char *, size_t, char *, size_t, void *),
    void *context, PromptBar help) {
  int left = keepoutArea + 32, right = gsGlobal->Width - left;
  int top = 62, bottom = gsGlobal->Height - 28;
  int line = getFontLineHeight(), step = line + line / 3;
  drawFileManagerModal(left, top, right, bottom, title);
  char fitted[PATH_MAX + 160];
  fileManagerFitText(subtitle, right - left - 32, fitted, sizeof(fitted), 1);
  int y = top + line + 30;
  drawTextWindow(left + 16, y, right - 16, y + line, 14,
                 FontMainColor, ALIGN_LEFT, fitted);
  y += line + 8;
  drawFileManagerWrapped(notice, left + 16, y, right - 16, 2, HeaderTextColor);
  y += 2 * line + 12;
  int visible = uiMenuPanelRows(1 + (bottom - 2 * line - 28 - y) / step);
  int first = uiMenuFirstRow(modal ? modal->list.first : 0, visible, selected, count);
  int rowRight = right - 10 - (count > visible ? 14 : 0);
  char name[PATH_MAX+16],detail[PATH_MAX+16];
  if(modal) {
    modal->list.first=first;
    uiListScrollbarDraw(&modal->list.pageFocus.scrollbar,right-16,y,y+(visible-1)*step+line,
                        count,first,visible,14,1);
    if(!modal->list.initialized)fileMenuResume(&modal->list);
    if(selected>=0 && selected<count && row(selected,name,sizeof(name),detail,sizeof(detail),context)) {
      fileMenuClip(left+6,y-10,rowRight,bottom-line-16);
      fileMenuFocus(&modal->list,selected,left+18,y+(selected-first)*step,rowRight-8,name);
      fileMenuUnclip();
    }
  }
  for (int i = first; i < count && i < first + visible; i++) {
    if (!row(i, name, sizeof(name), detail, sizeof(detail), context)) continue;
    int rowY = y + (i - first) * step;
    fileMenuAction(left+18,rowY,rowRight-8,name,
                   modal && modal->destructiveFrom>=0 && i>=modal->destructiveFrom);
  }
  drawFileManagerModalHelp(left, right, bottom, help);
  presentBrowserFrame();
}

static int validFileName(const char *name) {
  return name[0] != '\0' && strcmp(name, ".") && strcmp(name, "..") &&
         strpbrk(name, "/\\:") == NULL;
}

static const char *const keyboardRows[] = {
    "1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM", " ._-"
};
enum {
  KEYBOARD_COLUMNS = 10,
  KEYBOARD_ROWS = sizeof(keyboardRows) / sizeof(*keyboardRows),
  KEYBOARD_LETTER_ROW = 1,
  KEYBOARD_SPACE_WIDTH = 5
};

// Measure the stagger in half-columns so navigation and drawing use the same centers.
static int keyboardKeyWidth(int row, int key) {
  return keyboardRows[row][key] == ' ' ? KEYBOARD_SPACE_WIDTH : 1;
}

static int keyboardKeyLeft(int row, int key) {
  int length = (int)strlen(keyboardRows[row]);
  int extra = row == KEYBOARD_ROWS - 1 ? KEYBOARD_SPACE_WIDTH - 1 : 0;
  return KEYBOARD_COLUMNS - length - extra + 2 * (key + (key ? extra : 0));
}

static int keyboardKeyCenter(int row, int key) {
  return keyboardKeyLeft(row, key) + keyboardKeyWidth(row, key);
}

static int keyboardClosestKey(int row, int center) {
  int closest = 0;
  for (int key = 1; keyboardRows[row][key]; key++) {
    if (abs(keyboardKeyCenter(row, key) - center) <
        abs(keyboardKeyCenter(row, closest) - center))
      closest = key;
  }
  return closest;
}

static const char *keyboardLabel(int row,int key,int lowerCase,char label[2]) {
  label[0]=keyboardRows[row][key];
  label[1]='\0';
  if(lowerCase && label[0]>='A' && label[0]<='Z')label[0]+='a'-'A';
  return label[0]==' '?lunaText("Space"):label;
}

static int editBrowserText(const char *title, char *name, size_t capacity,
                           size_t maxLength, int allowEmpty) {
  int selectedRow = KEYBOARD_LETTER_ROW, selectedKey = 0;
  int selectedCenter = keyboardKeyCenter(selectedRow, selectedKey);
  int lowerCase = 0;
  char message[96] = "";
  LunaMenuFocus keyFocus={0};
  pollInput();
  if (maxLength >= capacity)
    maxLength = capacity - 1;
  while (1) {
    int left = keepoutArea + 24, right = gsGlobal->Width - left;
    int line = getFontLineHeight();
    int top = 54, bottom = gsGlobal->Height - 24;
    if(browserPageSection) {
      left=gsGlobal->Width*32/640;right=gsGlobal->Width*506/640;
      top=gsGlobal->Height*99/480;bottom=gsGlobal->Height*382/480;
    }
    int length = strlen(name);
    char visible[FILE_MANAGER_NAME_MAX + 8];
    fileManagerFitText(name, right - left - 40, visible, sizeof(visible), 1);
    if(browserPageSection) {
      LunaCubePageFocus focus={.selected=-1};
      LunaCubePage page={.title=title,.sectionTitle=browserPageSection,
          .count=-1,.libraryFooter=1,.browserLayout=1};
      uiCubeHubPageDraw(&page,0,&focus);
    } else drawFileManagerModal(left, top, right, bottom, title);
    int fieldTop = top + (browserPageSection ? 12 : line + 32);
    gsKit_prim_sprite(gsGlobal, left + 14, fieldTop, right - 14,
                      fieldTop + line + 12, 14,
                      glassPresetColor(0x06, 0x12, 0x22, 0x70));
    drawTextWindow(left + 22, fieldTop + 6, right - 22,
                   fieldTop + 6 + line, 15, FontMainColor, ALIGN_LEFT, visible);
    int gridTop = fieldTop + line + 26;
    int editTop = bottom - (browserPageSection ? line + 12 : 2 * line + 16);
    int messageTop = editTop - line - 4;
    int step = (messageTop - 4 - gridTop - line) / (KEYBOARD_ROWS - 1);
    int cell = (right - left - 28) / KEYBOARD_COLUMNS;
    int spaceX=left+14+keyboardKeyLeft(KEYBOARD_ROWS-1,0)*cell/2;
    int spaceY=gridTop+(KEYBOARD_ROWS-1)*step;
    gsKit_prim_sprite(gsGlobal,spaceX+1,spaceY,spaceX+KEYBOARD_SPACE_WIDTH*cell-3,spaceY+line,14,
                      glassPresetColor(0x06,0x12,0x22,0x70));
    int keyX=left+14+keyboardKeyLeft(selectedRow,selectedKey)*cell/2;
    int keyWidth=keyboardKeyWidth(selectedRow,selectedKey)*cell;
    char label[2];
    int width=uiMenuInkWidth(keyboardLabel(selectedRow,selectedKey,lowerCase,label),keyWidth);
    fileMenuClip(left+4,fieldTop+line+12,right-4,messageTop);
    uiMenuRowFocusRepeat(&keyFocus,selectedRow*KEYBOARD_COLUMNS+selectedKey,0,
                         keyX+(keyWidth-width)/2,gridTop+selectedRow*step,width,line,1);
    fileMenuUnclip();
    for (int row = 0; row < KEYBOARD_ROWS; row++) {
      int y = gridTop + row * step;
      for (int key = 0; keyboardRows[row][key]; key++) {
        int x = left + 14 + keyboardKeyLeft(row, key) * cell / 2;
        int end = x + keyboardKeyWidth(row, key) * cell;
        const char *text=keyboardLabel(row,key,lowerCase,label);
        int glyphWidth=uiMenuInkWidth(text,end-x);
        uiMenuInkDraw(x+(end-x-glyphWidth)/2,y,end,15,text,0,LUNA_INK_LABEL,1);
      }
    }
    char fitted[128];
    fileManagerFitText(message, right - left - 28, fitted, sizeof(fitted), 0);
    drawTextWindow(left + 14, messageTop, right - 14, messageTop + line, 15,
                   ErrorTextColor, ALIGN_LEFT, fitted);
    const ButtonPrompt edit[] = {
        {ICON_CROSS, lunaText("Type")}, {ICON_SQUARE, lunaText("Space")},
        {ICON_TRIANGLE, lunaText("Delete")}, {ICON_R1, lunaText("Case")}};
    drawPromptBar(left + 14, editTop, right - 14, editTop + line, 15,
                  FooterTextColor, (PromptBar){NULL, edit, 4});
    PromptBar done = PROMPT_TWO(ICON_START, lunaText("Save"), ICON_CIRCLE, lunaText("Cancel"));
    if (browserPageSection)
      drawPromptBar(20, gsGlobal->Height - footerHeight + 8, gsGlobal->Width - 20,
                    gsGlobal->Height, 8, FooterTextColor, done);
    else
      drawPromptBar(left + 14, bottom - line - 12, right - 14,
                    bottom - 8, 14, FooterTextColor, done);
    presentBrowserFrame();
    // Keep the glow live without repeating character insertion or deletion.
    int input = readInput();
    if (input & PAD_CIRCLE)
      return 0;
    if (input & PAD_START) {
      if (length <= maxLength && (validFileName(name) ||
          (!name[0] && allowEmpty)))
        return 1;
      snprintf(message, sizeof(message), lunaText("Enter a valid name (%u characters max)."),
               (unsigned)maxLength);
    } else if (input & PAD_TRIANGLE) {
      if (length > 0) {
        length--;
        while (length > 0 && ((unsigned char)name[length] & 0xC0) == 0x80) length--;
        name[length] = '\0';
      }
      message[0] = '\0';
    } else if (input & PAD_R1) {
      lowerCase = !lowerCase;
    } else if (input & (PAD_CROSS | PAD_SQUARE)) {
      if (length >= maxLength) {
        snprintf(message, sizeof(message), lunaText("Name is at its length limit."));
      } else {
        char letter = input & PAD_SQUARE ? ' ' : keyboardRows[selectedRow][selectedKey];
        if (lowerCase && letter >= 'A' && letter <= 'Z')
          letter += 'a' - 'A';
        name[length] = letter;
        name[length + 1] = '\0';
        message[0] = '\0';
      }
    } else if (input & (PAD_LEFT | PAD_RIGHT)) {
      int length = (int)strlen(keyboardRows[selectedRow]);
      int direction = input & PAD_LEFT ? -1 : 1;
      selectedKey = (selectedKey + direction + length) % length;
      selectedCenter = keyboardKeyCenter(selectedRow, selectedKey);
    } else if (input & (PAD_UP | PAD_DOWN)) {
      int direction = input & PAD_UP ? -1 : 1;
      selectedRow = (selectedRow + direction + KEYBOARD_ROWS) % KEYBOARD_ROWS;
      selectedKey = keyboardClosestKey(selectedRow, selectedCenter);
    }
  }
}

static int editFileName(const char *title, char *name, size_t capacity,
                        size_t maxLength) {
  return editBrowserText(title, name, capacity, maxLength,
      !strcmp(title, lunaText("UDPFS console IP")));
}

static void formatBytes(uint64_t bytes, char *text, size_t size) {
  if (bytes >= 1048576)
    snprintf(text, size, lunaText("%llu.%02llu MiB (%llu bytes)"),
             (unsigned long long)(bytes / 1048576),
             (unsigned long long)((bytes % 1048576) * 100 / 1048576),
             (unsigned long long)bytes);
  else
    snprintf(text, size, lunaText("%llu bytes"), (unsigned long long)bytes);
}

static void fileManagerItemSummary(int count, int transfer, int move,
                                    char *text, size_t size) {
  const char *single = !transfer ? "1 item" :
      move ? "1 item ready to move" : "1 item ready to copy";
  const char *multiple = !transfer ? "%d items" :
      move ? "%d items ready to move" : "%d items ready to copy";
  if (count == 1) snprintf(text, size, "%s", lunaText(single));
  else snprintf(text, size, lunaText(multiple), count);
}

static int getAvailableSpace(const char *root, uint64_t *bytes) {
  if (!strncmp(root, "pfs", 3)) {
    int zones = fileXioDevctl("pfs0:", PDIOC_ZONEFREE, NULL, 0, NULL, 0);
    int zoneSize = fileXioDevctl("pfs0:", PDIOC_ZONESZ, NULL, 0, NULL, 0);
    if (zones >= 0 && zoneSize > 0) {
      *bytes = (uint64_t)zones * zoneSize;
      return 1;
    }
  } else if (!strncmp(root, "mc0:", 4) || !strncmp(root, "mc1:", 4)) {
    int port = root[2] - '0';
    int type, freeClusters, formatted, result;
    mcInit(MC_TYPE_MC);
    if (mcGetInfo(port, 0, &type, &freeClusters, &formatted) >= 0 &&
        mcSync(0, NULL, &result) == 1 && result >= -1 &&
        freeClusters >= 0) {
      *bytes = (uint64_t)freeClusters * 1024;
      return 1;
    }
  }
  return 0;
}

static void showFileDetails(const BrowserRoot *roots, int rootCount,
                            const BrowserPane *pane, int folder) {
  char path[PATH_MAX + 1];
  const char *kind = lunaText("Drive");
  int root = pane->root < 0 ? pane->rootSelected : pane->root;
  if (root < 0 || root >= rootCount)
    return;
  snprintf(path, sizeof(path), "%s", roots[root].path);
  if (!folder && pane->root >= 0 && pane->visibleCount > 0) {
    if (!joinPath(path, sizeof(path), pane->path,
                  browserPaneEntry(pane, pane->selected)->name))
      return;
    kind = browserPaneEntry(pane, pane->selected)->isDirectory ? lunaText("Folder") : lunaText("File");
  } else if (pane->root >= 0) {
    snprintf(path, sizeof(path), "%s", pane->path);
    kind = lunaText("Folder");
  }
  struct stat info;
  int hasSize = stat(path, &info) == 0 && !S_ISDIR(info.st_mode);
  uint64_t freeBytes = 0;
  int hasFree = getAvailableSpace(roots[root].path, &freeBytes);
  char sizeText[88], freeText[88];
  if (hasSize)
    formatBytes((uint64_t)info.st_size, sizeText, sizeof(sizeText));
  else
    snprintf(sizeText, sizeof(sizeText), lunaText("Not calculated"));
  if (hasFree)
    formatBytes(freeBytes, freeText, sizeof(freeText));
  else
    snprintf(freeText, sizeof(freeText), lunaText("Unavailable on this drive"));
  int scroll = 0;
  int line = getFontLineHeight();
  int left = keepoutArea + 42, right = gsGlobal->Width - left;
  int top = 56, bottom = gsGlobal->Height - 28;
  // Wrap on measured UTF-8 boundaries; paths remain readable at every font size.
  size_t offsets[PATH_MAX + 2];
  int lines = 0;
  size_t offset = 0, length = strlen(path);
  while (offset < length) {
    offsets[lines++] = offset;
    size_t end = offset;
    char segment[PATH_MAX + 1];
    do {
      size_t next = end + 1;
      while (next < length && ((unsigned char)path[next] & 0xC0) == 0x80) next++;
      memcpy(segment, path + offset, next - offset);
      segment[next - offset] = '\0';
      if (end > offset && (int)getLineWidth(segment) > right - left - 32) break;
      end = next;
    } while (end < length);
    offset = end;
  }
  offsets[lines] = length;
  int pathTop = top + 7 * line + 44;
  int visible = (bottom - line - 24 - pathTop) / line;
  if (visible < 1) visible = 1;
  BrowserSelector scrolling={0};
  fileMenuResume(&scrolling);
  while (1) {
    drawFileManagerModal(left, top, right, bottom, lunaText("File details"));
    int y = top + line + 28;
    char fitted[128];
    uiMenuInkDraw(left+16,y,right-16,14,kind,0,LUNA_INK_HEADING,1);
    y += line + 8;
    drawTextWindow(left + 16, y, right - 16, y + line, 14,
                   HeaderTextColor, ALIGN_LEFT, lunaText("SIZE"));
    fileManagerFitText(sizeText, right - left - 32, fitted, sizeof(fitted), 0);
    drawTextWindow(left + 16, y + line, right - 16, y + 2 * line, 14,
                   FontMainColor, ALIGN_LEFT, fitted);
    y += 2 * line + 4;
    drawTextWindow(left + 16, y, right - 16, y + line, 14,
                   HeaderTextColor, ALIGN_LEFT, lunaText("AVAILABLE SPACE"));
    fileManagerFitText(freeText, right - left - 32, fitted, sizeof(fitted), 0);
    drawTextWindow(left + 16, y + line, right - 16, y + 2 * line, 14,
                   FontMainColor, ALIGN_LEFT, fitted);
    y += 2 * line + 4;
    drawTextWindow(left + 16, y, right - 16, y + line, 14,
                   HeaderTextColor, ALIGN_LEFT, lunaText("FULL PATH"));
    for (int row = 0; row < visible && scroll + row < lines; row++) {
      char segment[PATH_MAX + 1];
      size_t start = offsets[scroll + row];
      size_t count = offsets[scroll + row + 1] - start;
      memcpy(segment, path + start, count); segment[count] = '\0';
      drawTextWindow(left + 16, pathTop + row * line, right - 16,
                     pathTop + (row + 1) * line, 14,
                     FontMainColor, ALIGN_LEFT, segment);
    }
    drawFileManagerModalHelp(left, right, bottom, PROMPT_TWO(
        ICON_DPAD, lunaText("Scroll path"), ICON_CIRCLE, lunaText("Back")));
    presentBrowserFrame();
    int input = fileMenuInput(&scrolling);
    if (input & (PAD_CIRCLE | PAD_TRIANGLE)) return;
    if ((input & PAD_DOWN) && scroll + visible < lines) scroll++;
    if ((input & PAD_UP) && scroll > 0) scroll--;
  }
}

enum FileAction {
  FILE_ACTION_DETAILS,
  FILE_ACTION_RENAME,
  FILE_ACTION_NEW_FOLDER,
  FILE_ACTION_MOVE,
  FILE_ACTION_COPY,
  FILE_ACTION_DELETE,
  FILE_ACTION_DELETE_MARKED,
  FILE_ACTION_REFRESH,
  FILE_ACTION_FILTER,
  FILE_ACTION_CLEAR_FILTER,
  FILE_ACTION_SORT_NAME,
  FILE_ACTION_SORT_SIZE,
  FILE_ACTION_SORT_DATE,
  FILE_ACTION_MARK_ALL,
  FILE_ACTION_INVERT,
  FILE_ACTION_QUEUE,
  FILE_ACTION_VIEW_TEXT,
  FILE_ACTION_LAUNCH_ELF,
};

enum {
  FILE_ACTION_OPEN = FILE_ACTION_LAUNCH_ELF + 1,
  FILE_ACTION_COPY_ITEM, FILE_ACTION_MOVE_ITEM,
  FILE_ACTION_FOLDER_MENU, FILE_ACTION_SORT_MENU, FILE_ACTION_SELECTION_MENU,
  FILE_ACTION_CLEAR_QUEUE, FILE_ACTION_COPY_MARKED, FILE_ACTION_MOVE_MARKED,
  FILE_ACTION_FOLDER_DETAILS, FILE_ACTION_ADD_APP
};

typedef struct {
  int actions[12];
  int count;
} FileActionMenu;

static const char *fileActionLabel(int action) {
  static const char *const labels[] = {
      "Details", "Rename", "New folder", "Move here", "Paste here",
      "Delete", "Delete marked items", "Refresh folder", "Filter names",
      "Clear filter", "Name", "Size", "Date",
      "Mark all listed items", "Invert listed marks", "Review tray",
      "View as text", "Launch ELF", "Open", "Copy", "Move",
      "Folder options", "Sort by", "Selection", "Clear tray", "Copy", "Move", "Folder details", "Add to Apps"};
  return lunaText(labels[action]);
}

// Menus remain anchored to the selected row, including on the last visible row.
static int chooseFileAction(const BrowserPane *pane, const CopyQueue *queue,
                            int folderMenu) {
  int page = folderMenu ? FILE_ACTION_FOLDER_MENU : 0;
  int selected = 0;
  int saved[2] = {0, 0},savedFirst[2]={0,0};
  BrowserSelector selector={0};
  fileMenuResume(&selector);
  const BrowserEntry *entry = pane->root >= 0 ?
      browserPaneEntry(pane, pane->selected) : NULL;
  while (1) {
    FileActionMenu menu = {0};
    const char *title = entry ? entry->name : pane->root < 0 &&
        pane->rootSelected < fileManagerScene.rootCount ?
        fileManagerScene.roots[pane->rootSelected].label : lunaText("Folder");
    if (!page) {
      if (pane->root < 0 && fileManagerScene.rootCount > 0)
        menu.actions[menu.count++] = FILE_ACTION_OPEN;
      if (entry && !pane->scanning) {
        menu.actions[menu.count++] = FILE_ACTION_OPEN;
        menu.actions[menu.count++] = FILE_ACTION_COPY_ITEM;
        menu.actions[menu.count++] = FILE_ACTION_MOVE_ITEM;
        menu.actions[menu.count++] = FILE_ACTION_RENAME;
        if (!entry->isDirectory && lunaFileKind(entry->name) == LUNA_FILE_ELF)
          menu.actions[menu.count++] = FILE_ACTION_ADD_APP;
        if (!entry->isDirectory && lunaFileKind(entry->name) != LUNA_FILE_TEXT)
          menu.actions[menu.count++] = FILE_ACTION_VIEW_TEXT;
      }
      menu.actions[menu.count++] = FILE_ACTION_DETAILS;
      if (pane->root >= 0) menu.actions[menu.count++] = FILE_ACTION_FOLDER_MENU;
      if (queue->count) menu.actions[menu.count++] = FILE_ACTION_SELECTION_MENU;
      if (entry && !pane->scanning) menu.actions[menu.count++] = FILE_ACTION_DELETE;
    } else if (page == FILE_ACTION_FOLDER_MENU) {
      title = lunaText("Folder options");
      if (queue->count && pane->root >= 0)
        menu.actions[menu.count++] = fileManagerScene.move && *fileManagerScene.move ?
            FILE_ACTION_MOVE : FILE_ACTION_COPY;
      if (pane->root >= 0 && !pane->scanning) {
        menu.actions[menu.count++] = FILE_ACTION_NEW_FOLDER;
        menu.actions[menu.count++] = FILE_ACTION_SORT_MENU;
        menu.actions[menu.count++] = FILE_ACTION_FILTER;
        if (pane->filter[0]) menu.actions[menu.count++] = FILE_ACTION_CLEAR_FILTER;
        menu.actions[menu.count++] = FILE_ACTION_REFRESH;
        if (pane->visibleCount || queue->count)
          menu.actions[menu.count++] = FILE_ACTION_SELECTION_MENU;
      }
      menu.actions[menu.count++] = FILE_ACTION_FOLDER_DETAILS;
    } else if (page == FILE_ACTION_SORT_MENU) {
      title = lunaText("Sort by");
      menu.actions[menu.count++] = FILE_ACTION_SORT_NAME;
      menu.actions[menu.count++] = FILE_ACTION_SORT_SIZE;
      menu.actions[menu.count++] = FILE_ACTION_SORT_DATE;
    } else {
      title = lunaText("Selection");
      if (pane->root >= 0 && !pane->scanning && pane->visibleCount) {
        menu.actions[menu.count++] = FILE_ACTION_MARK_ALL;
        menu.actions[menu.count++] = FILE_ACTION_INVERT;
      }
      if (queue->count) {
        menu.actions[menu.count++] = FILE_ACTION_COPY_MARKED;
        menu.actions[menu.count++] = FILE_ACTION_MOVE_MARKED;
        menu.actions[menu.count++] = FILE_ACTION_QUEUE;
        menu.actions[menu.count++] = FILE_ACTION_CLEAR_QUEUE;
        menu.actions[menu.count++] = FILE_ACTION_DELETE_MARKED;
      }
    }
    if (!menu.count) return -1;
    if (selected >= menu.count) selected = menu.count - 1;
    int left = keepoutArea + 10, right = gsGlobal->Width - left;
    int width = (right - left) * 3 / 5;
    int line = getFontLineHeight(), step = line + 8;
    int maxRows = uiMenuPanelRows((gsGlobal->Height - 48 - 2 * line - 48) / step);
    int rows = menu.count < maxRows ? menu.count : maxRows;
    int height = 2 * line + 48 + rows * step;
    FileManagerLayout layout = fileManagerLayout();
    int focus = pane->root < 0 ? pane->rootSelected : pane->selected;
    int top = layout.listTop + (focus-fileManagerScene.window.list.first) * layout.rowStep - 8;
    if (top + height > gsGlobal->Height - 24) top = gsGlobal->Height - 24 - height;
    if (top < 24) top = 24;
    int x = right - width - 12, bottom = top + height;
    drawFileManagerModal(x, top, x + width, bottom, title);
    int first = uiMenuFirstRow(selector.first, rows, selected, menu.count);
    selector.first=first;
    int rowRight = x + width - 8 - (menu.count > rows ? 14 : 0);
    uiListScrollbarDraw(&selector.pageFocus.scrollbar,x+width-14,top+line+30,top+line+30+rows*step,
                        menu.count,first,rows,14,1);
    fileMenuClip(x+4,top+line+20,rowRight,bottom-line-16);
    fileMenuFocus(&selector,selected,x+16,top+line+30+(selected-first)*step,
                  rowRight-20,fileActionLabel(menu.actions[selected]));
    fileMenuUnclip();
    for (int i = first; i < menu.count && i < first + rows; i++) {
      int y = top + line + 30 + (i - first) * step;
      int action = menu.actions[i];
      int submenu = action == FILE_ACTION_FOLDER_MENU ||
          action == FILE_ACTION_SORT_MENU || action == FILE_ACTION_SELECTION_MENU;
      fileMenuAction(x+16,y,rowRight-20,fileActionLabel(action),
                     action==FILE_ACTION_DELETE || action==FILE_ACTION_DELETE_MARKED);
      const char *detail = submenu ? ">" :
          page == FILE_ACTION_SORT_MENU && action - FILE_ACTION_SORT_NAME == (int)pane->sort ? "*" : "";
      uiMenuInkDraw(rowRight-20,y,rowRight-6,14,detail,1,LUNA_INK_LABEL,1);
    }
    drawFileManagerModalHelp(x, x + width, bottom, PROMPT_TWO(
        ICON_CROSS, lunaText("Select"), ICON_CIRCLE, lunaText("Back")));
    presentBrowserFrame();
    int input = fileMenuInput(&selector);
    if (input & PAD_TRIANGLE) return -1;
    if (input & (PAD_CIRCLE | PAD_LEFT)) {
      if (!page || (folderMenu && page == FILE_ACTION_FOLDER_MENU)) return -1;
      if (page == FILE_ACTION_SORT_MENU ||
          (page == FILE_ACTION_SELECTION_MENU && saved[1] >= 0)) {
        page = FILE_ACTION_FOLDER_MENU; selected = saved[1];
      } else { page = 0; selected = saved[0]; }
      selector=(BrowserSelector){.first=savedFirst[page==FILE_ACTION_FOLDER_MENU]};
      fileMenuResume(&selector);
    } else if (input & PAD_UP) selected = fileMenuMove(selected,menu.count,-1);
    else if (input & PAD_DOWN) selected = fileMenuMove(selected,menu.count,1);
    else if (input & (PAD_CROSS | PAD_RIGHT)) {
      int action = menu.actions[selected];
      if (action == FILE_ACTION_FOLDER_MENU || action == FILE_ACTION_SORT_MENU ||
          action == FILE_ACTION_SELECTION_MENU) {
        if (!page) { saved[0] = selected; saved[1] = -1; }
        else if (page == FILE_ACTION_FOLDER_MENU) saved[1] = selected;
        savedFirst[page==FILE_ACTION_FOLDER_MENU]=first;
        page = action; selected = 0;
        selector=(BrowserSelector){0};
        fileMenuResume(&selector);
      } else if (input & PAD_CROSS) {
        return action;
      }
    }
  }
}

static void selectPaneEntry(BrowserPane *pane, const char *name) {
  if (!browserPaneRefresh(pane, name)) {
    fileMenuRoots(&fileManagerScene.window,pane);
    pane->selected = 0;
  } else fileMenuSwitch(&fileManagerScene.window,fileManagerScene.window.list.first);
}

static void renamePaneEntry(BrowserPane *pane, const BrowserRoot *roots,
                            CopyQueue *queue,
                            char *status, size_t statusSize) {
  if (pane->root < 0 || pane->visibleCount == 0)
    return;
  char source[PATH_MAX + 1], destination[PATH_MAX + 1];
  char name[PATH_MAX + 1];
  const char *oldName = browserPaneEntry(pane, pane->selected)->name;
  if (!joinPath(source, sizeof(source), pane->path, oldName)) {
    snprintf(status, statusSize, lunaText("The current path is too long."));
    return;
  }
  snprintf(name, sizeof(name), "%s", oldName);
  size_t limit = !strncmp(roots[pane->root].path, "mc", 2) ? 31 :
                 FILE_MANAGER_NAME_MAX;
  if (!editFileName(lunaText("Rename"), name, sizeof(name), limit))
    return;
  if (!strcmp(name, oldName))
    return;
  if (!joinPath(destination, sizeof(destination), pane->path, name)) {
    snprintf(status, statusSize, lunaText("The new path is too long."));
    return;
  }
  struct stat info;
  if (stat(destination, &info) == 0) {
    snprintf(status, statusSize, lunaText("That name already exists."));
    return;
  }
  if (rename(source, destination) != 0) {
    snprintf(status, statusSize, lunaText("Rename failed on this drive."));
    return;
  }
  int cleared = 0;
  for (int index = 0; index < queue->count;) {
    if (pathWithin(queue->items[index].path, source) ||
        pathWithin(source, queue->items[index].path)) {
      queueRemove(queue, index);
      cleared++;
    } else {
      index++;
    }
  }
  selectPaneEntry(pane, name);
  if (cleared)
    snprintf(status, statusSize, lunaText("Renamed to %s; %d affected marks cleared."),
             name, cleared);
  else
    snprintf(status, statusSize, lunaText("Renamed to %s"), name);
}

static void createPaneFolder(BrowserPane *pane, const BrowserRoot *roots,
                             char *status, size_t statusSize) {
  if (pane->root < 0)
    return;
  char name[PATH_MAX + 1] = "";
  char path[PATH_MAX + 1];
  size_t limit = !strncmp(roots[pane->root].path, "mc", 2) ? 31 :
                 FILE_MANAGER_NAME_MAX;
  if (!editFileName(lunaText("New folder"), name, sizeof(name), limit))
    return;
  if (!joinPath(path, sizeof(path), pane->path, name)) {
    snprintf(status, statusSize, lunaText("The folder path is too long."));
    return;
  }
  struct stat info;
  if (stat(path, &info) == 0) {
    snprintf(status, statusSize, lunaText("That name already exists."));
    return;
  }
  if (mkdir(path, 0777) != 0) {
    snprintf(status, statusSize, lunaText("Could not create folder on this drive."));
    return;
  }
  selectPaneEntry(pane, name);
  snprintf(status, statusSize, lunaText("Created folder %s"), name);
}

static void drawFileManagerPane(int x1, int y1, int x2, int y2, int active) {
  gsKit_prim_sprite(gsGlobal, x1, y1, x2, y2, 3,
                    glassPresetColor(0x08, 0x19, 0x2C, active ? 0x38 : 0x24));
  gsKit_prim_sprite(gsGlobal, x1, y1, x2, y1 + 1, 4,
                    glassPresetColor(0x78, 0x9A, 0xB0, 0x30));
}

static void drawFileManagerItemIcon(int x, int y, int root, int directory,
                                    int active) {
  uint64_t color = glassPresetColor(0x78, 0xBD, 0xD7,
                                    active ? 0x68 : 0x3C);
  if (root) {
    gsKit_prim_sprite(gsGlobal, x, y + 6, x + 16, y + 16, 5, color);
    gsKit_prim_sprite(gsGlobal, x + 2, y + 8, x + 14, y + 12, 6,
                      glassPresetColor(0x08, 0x20, 0x32, 0x70));
    gsKit_prim_sprite(gsGlobal, x + 3, y + 14, x + 5, y + 15, 6,
                      ColorSelected);
  } else if (directory) {
    gsKit_prim_sprite(gsGlobal, x, y + 5, x + 7, y + 8, 5, color);
    gsKit_prim_sprite(gsGlobal, x, y + 8, x + 16, y + 17, 5, color);
  } else {
    gsKit_prim_sprite(gsGlobal, x + 2, y + 4, x + 14, y + 18, 5, color);
    gsKit_prim_sprite(gsGlobal, x + 4, y + 7, x + 12, y + 8, 6,
                      glassPresetColor(0x08, 0x20, 0x32, 0x70));
  }
}

static void drawFileManagerFooter(int left, int right, PromptBar footer) {
  int top = gsGlobal->Height - footerHeight;
  int bottom = gsGlobal->Height - FILE_MANAGER_GLASS_MARGIN;
  gsKit_prim_sprite(gsGlobal, FILE_MANAGER_GLASS_MARGIN + 2, top,
                    gsGlobal->Width - FILE_MANAGER_GLASS_MARGIN - 2,
                    bottom, 3, glassPresetColor(0x02, 0x10, 0x22, 0x48));
  gsKit_prim_sprite(gsGlobal, left + 8, top, right - 8, top + 1, 4,
                    glassPresetColor(0x55, 0x9A, 0xB8, 0x48));
  if (footer.note != NULL || footer.count > 0) {
    drawMenuPromptBar(&fileFooterTransitions[1],left + 8, top + 6, right - 8, bottom, 0,
                      FooterTextColor, footer,1);
    return;
  }
  const ButtonPrompt controls[] = {
      {ICON_CROSS, lunaText("Open")}, {ICON_SQUARE, lunaText("Select")},
      {ICON_TRIANGLE, lunaText("Options")}, {ICON_CIRCLE, lunaText("Back")}};
  drawMenuPromptBar(&fileFooterTransitions[1],left + 8, top + 6, right - 8, bottom, 0,
                    FooterTextColor, (PromptBar){NULL, controls, 4},1);
}


// Fit a complete UTF-8 string onto one line, retaining the useful end of paths.

static void fileManagerFitText(const char *text, int width,
                               char *out, size_t capacity, int tail) {
  if (!capacity) return;
  out[0] = '\0';
  if (width <= 0) return;
  size_t length = strlen(text);
  if (length < capacity && (int)getLineWidth(text) <= width) {
    memcpy(out, text, length + 1);
    return;
  }
  if (capacity < 4 || (int)getLineWidth("...") > width) return;
  // Search UTF-8 boundaries in logarithmic passes rather than repeatedly
  // measuring a long path one character at a time on every rendered frame.
  int low = 0, high = (int)length;
  size_t best = tail ? length : 0;
  while (low <= high) {
    int middle = low + (high - low) / 2;
    size_t cut = (size_t)middle;
    if (tail) {
      while (cut < length && ((unsigned char)text[cut] & 0xc0) == 0x80) cut++;
      if (length - cut + 4 > capacity) { low = middle + 1; continue; }
      snprintf(out, capacity, "...%s", text + cut);
    } else {
      while (cut && ((unsigned char)text[cut] & 0xc0) == 0x80) cut--;
      if (cut + 4 > capacity) { high = middle - 1; continue; }
      memcpy(out, text, cut);
      memcpy(out + cut, "...", 4);
    }
    if ((int)getLineWidth(out) <= width) {
      best = cut;
      if (tail) high = middle - 1; else low = middle + 1;
    } else {
      if (tail) low = middle + 1; else high = middle - 1;
    }
  }
  if (tail) snprintf(out, capacity, "...%s", text + best);
  else { memcpy(out, text, best); memcpy(out + best, "...", 4); }
}

static void drawFileManagerMark(int x, int y, int marked) {
  int size = 12;
  uint64_t edge = glassPresetColor(0x78, 0xBD, 0xD7, marked ? 0x78 : 0x38);
  gsKit_prim_sprite(gsGlobal, x, y, x + size, y + 1, 5, edge);
  gsKit_prim_sprite(gsGlobal, x, y + size - 1, x + size, y + size, 5, edge);
  gsKit_prim_sprite(gsGlobal, x, y, x + 1, y + size, 5, edge);
  gsKit_prim_sprite(gsGlobal, x + size - 1, y, x + size, y + size, 5, edge);
  if (marked)
    gsKit_prim_sprite(gsGlobal, x + 3, y + 3, x + size - 3, y + size - 3, 5, edge);
}


typedef struct {
  int from, to;
  uint32_t startMs;
} FileManagerTrayAnimation;
static FileManagerTrayAnimation fileManagerTray;

// This transition belongs only to the File Explorer drawer.
static int fileManagerTrayWidth(int target) {
  uint32_t now = uiNowMs(), elapsed = lunaAnimationElapsed(LUNA_ANIM_DIALOG,now - fileManagerTray.startMs);
  int progress = elapsed >= 140 ? 1000 : lunaNavEase((int)(elapsed * 1000U / 140));
  int width = fileManagerTray.from +
      (fileManagerTray.to - fileManagerTray.from) * progress / 1000;
  if (target != fileManagerTray.to) {
    fileManagerTray.from = width;
    fileManagerTray.to = target;
    fileManagerTray.startMs = now;
    if(lunaAnimationInstant(LUNA_ANIM_DIALOG))width=target;
  }
  return width;
}

static int fileManagerDetail(const BrowserEntry *entry,char *detail,size_t size,int available) {
  detail[0]='\0';
  if(!entry)snprintf(detail,size,"%s",lunaText("Drive"));
  else if(!entry->isDirectory && entry->hasSize)
    snprintf(detail,size,entry->size>=1048576?"%llu MB":"%llu KB",
             (unsigned long long)(entry->size>=1048576?entry->size/1048576:(entry->size+1023)/1024));
  int width=detail[0]?(int)getLineWidth(detail)+10:0;
  if(width>available/3){detail[0]='\0';return 0;}
  return width;
}

static void drawFileManagerContents(const BrowserRoot *roots, int rootCount,
                                 const BrowserPane *browser, const CopyQueue *queue,
                                 int trayCollapsed, const char *status, PromptBar footer,
                                 int progressPercent) {
  int left = keepoutArea + 10, right = gsGlobal->Width - left;
  int line = getFontLineHeight();
  FileManagerLayout layout = fileManagerLayout();
  int target = queue->count && !trayCollapsed ? (right - left) / 4 : 0;
  int trayWidth = fileManagerTrayWidth(target);
  int browserRight = right - (trayWidth > 0 ? trayWidth + 10 : 0);
  int total = browser->root < 0 ? rootCount : browser->visibleCount;
  int x1 = left + 10;
  int x2 = browserRight - 10 - (total > layout.visible ? 14 : 0);
  int selected = browser->root < 0 ? browser->rootSelected : browser->selected;
  BrowserSelector *selector=&fileManagerScene.window.list;
  int first=uiMenuFirstRow(selector->first,layout.visible,selected,total);
  selector->first=first;
  char text[PATH_MAX + 160], fitted[PATH_MAX + 160], summary[128];
  gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
  drawBrowserSheet(1);
  fileMenuHeading(left,headerHeight-line,right,lunaText("File Explorer"));
  drawFileManagerPane(left, layout.paneTop, browserRight, layout.paneBottom, 1);
  // A quiet parent trail and a stronger current folder form one location header.
  const char *folder = lunaText("Drives");
  text[0] = '\0';
  if (browser->root >= 0) {
    const char *relative = browser->path + strlen(roots[browser->root].path);
    while (*relative == '/') relative++;
    char path[PATH_MAX + 1];
    snprintf(path, sizeof(path), "%s", relative);
    size_t length = strlen(path);
    while (length && path[length - 1] == '/') path[--length] = '\0';
    const char *last = strrchr(path, '/');
    if (length) {
      // folder points into text's separate storage below after parent fitting.
      snprintf(fitted, sizeof(fitted), "%s", last ? last + 1 : path);
      if (last) path[last - path] = '\0'; else path[0] = '\0';
      snprintf(text, sizeof(text), "%s%s%s", roots[browser->root].label,
               path[0] ? "  >  " : "", path);
    } else {
      snprintf(fitted, sizeof(fitted), "%s", roots[browser->root].label);
      snprintf(text, sizeof(text), "%s", lunaText("Drives"));
    }
    char trail[PATH_MAX + 160], current[PATH_MAX + 160];
    snprintf(current, sizeof(current), "%s", fitted);
    // Convert parent separators into a readable, font-safe breadcrumb trail.
    for (char *c = text; *c; c++) if (*c == '/') *c = '>';
    fileManagerFitText(text, x2 - x1, trail, sizeof(trail), 1);
    drawTextWindow(x1 + 4, layout.paneTop + 4, x2 - 4,
                   layout.paneTop + 4 + line, 5, HeaderTextColor, ALIGN_LEFT, trail);
    fileManagerFitText(current, x2 - x1, fitted, sizeof(fitted), 0);
    folder = fitted;
  }
  uiMenuInkDraw(x1+4,layout.paneTop+line+6,x2-4,5,folder,0,LUNA_INK_HEADING,1);
  gsKit_prim_sprite(gsGlobal, x1, layout.listTop - 3, browserRight - 10,
                    layout.listTop - 2, 4,
                    glassPresetColor(0x78, 0x9A, 0xB0, 0x24));
  int isRoot=browser->root<0;
  unsigned marks = isRoot ? 0 :
      fileManagerRowMarks(&fileManagerScene.window, browser, queue, first, layout.visible);
  int nameLeft=x1+(isRoot?23:43);
  char detail[48];
  uiListScrollbarDraw(&selector->pageFocus.scrollbar,browserRight-16,layout.listTop,layout.listBottom,
                      total,first,layout.visible,5,1);
  if(selected>=0 && selected<total) {
    const BrowserEntry *item=isRoot?NULL:browserPaneEntry(browser,selected);
    int width=fileManagerDetail(item,detail,sizeof(detail),x2-nameLeft);
    fileMenuClip(x1,layout.listTop-2,x2,layout.listBottom);
    fileMenuFocus(selector,selected,nameLeft,layout.listTop+(selected-first)*layout.rowStep,
                  x2-width-4,isRoot?roots[selected].label:item->name);
    fileMenuUnclip();
  } else selector->pageFocus.menuFocus=(LunaMenuFocus){0};
  for (int index = first; index < total && index < first + layout.visible; index++) {
    int y = layout.listTop + (index - first) * layout.rowStep;
    const BrowserEntry *entry=isRoot?NULL:browserPaneEntry(browser,index);
    if (!isRoot) {
      int marked = (marks >> (index - first)) & 1u;
      if(marked || index==selected)drawFileManagerMark(x1,y+(line-12)/2,marked);
    }
    drawFileManagerItemIcon(x1+(isRoot?0:20),y,isRoot,entry && entry->isDirectory,index==selected);
    int detailWidth=fileManagerDetail(entry,detail,sizeof(detail),x2-nameLeft);
    uiMenuInkDraw(nameLeft,y,x2-detailWidth-4,5,isRoot?roots[index].label:entry->name,0,LUNA_INK_LABEL,1);
    if (detail[0])
      drawTextWindow(x2 - detailWidth, y, x2, y + line, 5,
                     HeaderTextColor, ALIGN_RIGHT, detail);
  }
  if (!total && !browser->scanning)
    drawTextWindow(x1 + 4, layout.listTop, x2, layout.listTop + line, 5,
                   FontMainColor, ALIGN_LEFT, lunaText("Nothing to show"));
  if (trayWidth > 0) {
    int trayLeft = right - trayWidth;
    drawFileManagerPane(trayLeft, layout.paneTop, right, layout.paneBottom, 0);
    // Avoid squeezing text while the drawer is entering or leaving.
    if (trayWidth >= target && trayWidth >= 90 && queue->count) {
      int tx1 = trayLeft + 10, tx2 = right - 10, y = layout.paneTop + 8;
      uiMenuInkDraw(tx1,y,tx2,5,lunaText("Selected items"),0,LUNA_INK_HEADING,1);
      y += line + 5;
      fileManagerFitText(fileManagerScene.move && *fileManagerScene.move ?
          lunaText("Ready to move") : lunaText("Ready to copy"), tx2 - tx1, fitted, sizeof(fitted), 0);
      drawTextWindow(tx1, y, tx2, y + line, 5, HeaderTextColor, ALIGN_LEFT, fitted);
      y += line + 12;
      int visible = (layout.paneBottom - line - 12 - y) / layout.rowStep;
      if (visible > 4) visible = 4;
      if (visible < 1) visible = 1;
      int firstItem = queue->count > visible ? queue->count - visible : 0;
      for (int i = firstItem; i < queue->count; i++) {
        const char *path = queue->items[i].path, *base = strrchr(path, '/');
        fileManagerFitText(base ? base + 1 : path, tx2 - tx1, fitted, sizeof(fitted), 0);
        drawTextWindow(tx1, y, tx2, y + line, 5, FontMainColor, ALIGN_LEFT, fitted);
        y += layout.rowStep;
      }
      if (firstItem) {
        snprintf(text, sizeof(text), lunaText("+%d more"), firstItem);
        fileManagerFitText(text, tx2 - tx1, fitted, sizeof(fitted), 0);
        drawTextWindow(tx1, layout.paneBottom - line - 6, tx2, layout.paneBottom - 6,
                       5, HeaderTextColor, ALIGN_LEFT, fitted);
      }
    }
  }
  int actionLeft = right - (right - left) * 2 / 5;
  fileManagerItemSummary(queue->count ? queue->count : total, queue->count > 0,
      fileManagerScene.move && *fileManagerScene.move, summary, sizeof(summary));
  if (progressPercent < 0 && footer.count == 0 && queue->count) {
    const ButtonPrompt ready[] = {
        {ICON_R1, lunaText("Tray")}, {ICON_START,
         fileManagerScene.move && *fileManagerScene.move ? lunaText("Move here") : lunaText("Paste here")}};
    drawMenuPromptBar(&fileFooterTransitions[4],actionLeft, layout.summaryTop, right - 8, layout.summaryTop + line,
                   5, FooterTextColor, (PromptBar){NULL, ready, browser->root >= 0 ? 2 : 1},1);
  }
  const char *message = status;
  if (progressPercent < 0 && footer.count == 0) {
    if (browser->root >= 0 && browser->truncated)
      message = browser->truncated == 1 ? lunaText("Listing limited by memory; some items are hidden.") :
                                         lunaText("Folder read failed; listing is incomplete.");
    else if ((!message || !*message) && browser->scanning) {
      snprintf(text, sizeof(text), lunaText("Reading folder... %d items"), browser->count);
      message = text;
    } else if ((!message || !*message) && browser->filter[0]) {
      snprintf(text, sizeof(text), lunaText("Filter: %s"), browser->filter);
      message = text;
    }
  }
  if (!message || !*message) message = summary;
  int statusRight = progressPercent < 0 && footer.count == 0 && queue->count ?
      actionLeft - 10 : right - 8;
  fileManagerFitText(message, statusRight - left - 8, fitted, sizeof(fitted), 0);
  drawTextWindow(left + 8, layout.summaryTop, statusRight, layout.summaryTop + line, 5,
                 HeaderTextColor, ALIGN_LEFT, fitted);
  if (progressPercent >= 0) {
    if (progressPercent > 100) progressPercent = 100;
    int filled = (right - left - 16) * progressPercent / 100;
    int y = gsGlobal->Height - footerHeight - 5;
    gsKit_prim_sprite(gsGlobal, left + 8, y, right - 8, y + 3, 5,
                      glassPresetColor(0x28, 0x38, 0x50, 0x60));
    if (filled > 0) {
      const float *accent=uiMenuAccentRGB(0);
      gsKit_prim_sprite(gsGlobal, left + 8, y, left + 8 + filled, y + 3, 5,
                        GS_SETREG_RGBA((int)(accent[0]*255),(int)(accent[1]*255),(int)(accent[2]*255),0x70));
    }
  }
  drawFileManagerFooter(left, right, footer);
}

static void drawFileManagerFrame(const BrowserRoot *roots, int rootCount,
    const BrowserPane *browser, const CopyQueue *queue, int trayCollapsed,
    const char *status, PromptBar footer, int progressPercent) {
  drawFileManagerContents(roots, rootCount, browser, queue, trayCollapsed,
                         status, footer, progressPercent);
  presentBrowserFrame();
}

typedef struct {
  const BrowserRoot *roots;
  int rootCount;
  BrowserPane *browser;
  const CopyQueue *queue;
  int trayCollapsed;
  uint64_t totalBytes;
  uint64_t bytes;
  uint64_t scannedBytes;
  int totalFiles;
  int files;
  int itemIndex;
  int itemCount;
  uint32_t startMs;
  uint32_t lastDrawMs;
  int cancelled;
} CopyProgress;

static int copyCancelled(CopyProgress *progress) {
  if (readInput() & PAD_CIRCLE)
    progress->cancelled = 1;
  return progress->cancelled;
}

static void showCopyProgress(CopyProgress *progress, const char *name,
                             int force) {
  // Force the start of each queued item. Files inside a folder share its timer.
  uint32_t now = uiNowMs();
  if (!force && now - progress->lastDrawMs < 250)
    return;
  progress->lastDrawMs = now;

  char status[160], footer[160];
  const char *basename = strrchr(name, '/');
  if (basename != NULL)
    name = basename + 1;
  uint32_t elapsed = now - progress->startMs;
  int percent = progress->totalBytes ?
      (int)((progress->bytes > progress->totalBytes ? progress->totalBytes :
             progress->bytes) * 100 / progress->totalBytes) : 100;
  uint64_t speedTenths = elapsed ?
      progress->bytes * 10000 / ((uint64_t)elapsed * 1048576) : 0;
  uint64_t secondsLeft = progress->bytes && progress->totalBytes > progress->bytes ?
      (progress->totalBytes - progress->bytes) * elapsed / progress->bytes / 1000 : 0;
  snprintf(status, sizeof(status), lunaText("%d/%d items  %d%%  %llu/%llu MiB  %llu.%llu MiB/s"),
           progress->itemIndex, progress->itemCount, percent,
           (unsigned long long)(progress->bytes / 1048576),
           (unsigned long long)((progress->totalBytes + 1048575) / 1048576),
           (unsigned long long)(speedTenths / 10),
           (unsigned long long)(speedTenths % 10));
  snprintf(footer, sizeof(footer), lunaText("ETA %llu:%02llu  %s"),
           (unsigned long long)(secondsLeft / 60),
           (unsigned long long)(secondsLeft % 60), name);
  drawFileManagerFrame(progress->roots, progress->rootCount, progress->browser,
                       progress->queue, progress->trayCollapsed, status,
                       PROMPT_NOTE(footer, ICON_CIRCLE, lunaText("Cancel")),
                       percent);
}

static int measureTree(const char *source, int depth, CopyProgress *progress) {
  struct stat info;
  if (depth > COPY_MAX_DEPTH || stat(source, &info) != 0 ||
      copyCancelled(progress))
    return -1;
  if (S_ISDIR(info.st_mode)) {
    DIR *directory = opendir(source);
    if (directory == NULL)
      return -1;
    struct dirent *item;
    while (1) {
      errno = 0;
      item = readdir(directory);
      if (!item) {
        int failed = errno != 0;
        if (closedir(directory) < 0) failed = 1;
        return failed ? -1 : 0;
      }
      char *child;
      int result;
      if (!strcmp(item->d_name, ".") || !strcmp(item->d_name, ".."))
        continue;
      child = malloc(PATH_MAX + 1);
      if (child == NULL) {
        closedir(directory);
        return -1;
      }
      if (!joinPath(child, PATH_MAX + 1, source, item->d_name)) {
        free(child);
        closedir(directory);
        return -1;
      }
      result = measureTree(child, depth + 1, progress);
      free(child);
      if (result != 0) {
        closedir(directory);
        return -1;
      }
    }
  }
  if (!S_ISREG(info.st_mode))
    return -1;
  progress->totalFiles++;
  if (info.st_size > 0)
    progress->scannedBytes += (uint64_t)info.st_size;
  uint32_t now = uiNowMs();
  if (now - progress->lastDrawMs >= 300) {
    char status[120];
    snprintf(status, sizeof(status), lunaText("Measuring queue: %d files, %llu MiB"),
             progress->totalFiles,
             (unsigned long long)(progress->scannedBytes / 1048576));
    drawFileManagerFrame(progress->roots, progress->rootCount, progress->browser,
                         progress->queue, progress->trayCollapsed, status,
                         PROMPT_ONE(ICON_CIRCLE, lunaText("Cancel measurement")), -1);
    progress->lastDrawMs = now;
  }
  return 0;
}

static int copyTree(const char *source, const char *destination, int depth,
                    CopyProgress *progress) {
  struct stat info;
  if (depth > COPY_MAX_DEPTH || stat(source, &info) != 0 ||
      copyCancelled(progress))
    return -1;
  if (S_ISDIR(info.st_mode)) {
    DIR *directory;
    struct dirent *item;
    if (mkdir(destination, 0777) != 0)
      return -1;
    directory = opendir(source);
    if (directory == NULL)
      return -1;
    while (1) {
      errno = 0;
      item = readdir(directory);
      if (!item) {
        int failed = errno != 0;
        if (closedir(directory) < 0) failed = 1;
        return failed ? -1 : 0;
      }
      char *paths;
      int result;
      if (!strcmp(item->d_name, ".") || !strcmp(item->d_name, ".."))
        continue;
      paths = malloc(2 * (PATH_MAX + 1));
      if (paths == NULL) {
        closedir(directory);
        return -1;
      }
      if (!joinPath(paths, PATH_MAX + 1, source, item->d_name) ||
          !joinPath(paths + PATH_MAX + 1, PATH_MAX + 1, destination,
                    item->d_name)) {
        free(paths);
        closedir(directory);
        return -1;
      }
      result = copyTree(paths, paths + PATH_MAX + 1, depth + 1, progress);
      free(paths);
      if (result != 0) {
        closedir(directory);
        return -1;
      }
    }
  }
  if (!S_ISREG(info.st_mode))
    return -1;
  int input = open(source, O_RDONLY);
  if (input < 0)
    return -1;
  int output = open(destination, O_WRONLY | O_CREAT | O_EXCL, 0666);
  if (output < 0) {
    close(input);
    return -1;
  }
  char *buffer = malloc(COPY_BUFFER_SIZE);
  int result = buffer == NULL ? -1 : 0;
  uint64_t copiedBytes = 0;
  progress->files++;
  showCopyProgress(progress, source, 0);
  while (result == 0 && !copyCancelled(progress)) {
    int bytes = read(input, buffer, COPY_BUFFER_SIZE);
    if (bytes < 0) {
      result = -1;
      break;
    }
    if (bytes == 0)
      break;
    for (int offset = 0; offset < bytes;) {
      int written = write(output, buffer + offset, bytes - offset);
      if (written <= 0) {
        result = -1;
        break;
      }
      offset += written;
    }
    if (result == 0) {
      copiedBytes += bytes;
      progress->bytes += bytes;
      showCopyProgress(progress, source, 0);
    }
  }
  if (progress->cancelled || copiedBytes != (uint64_t)info.st_size)
    result = -1;
  free(buffer);
  if (close(output) != 0)
    result = -1;
  if (close(input) != 0)
    result = -1;
  if (result != 0)
    unlink(destination);
  return result;
}

static int verifyTree(const char *source, const char *destination, int depth,
                      CopyProgress *progress) {
  struct stat sourceInfo, destinationInfo;
  if (depth > COPY_MAX_DEPTH || stat(source, &sourceInfo) != 0 ||
      stat(destination, &destinationInfo) != 0 || copyCancelled(progress))
    return -1;
  if (S_ISDIR(sourceInfo.st_mode)) {
    if (!S_ISDIR(destinationInfo.st_mode))
      return -1;
    DIR *directory = opendir(source);
    if (directory == NULL)
      return -1;
    struct dirent *item;
    int result = 0;
    while (1) {
      errno = 0;
      item = readdir(directory);
      if (!item) {
        if (errno) result = -1;
        break;
      }
      char *paths;
      if (!strcmp(item->d_name, ".") || !strcmp(item->d_name, ".."))
        continue;
      paths = malloc(2 * (PATH_MAX + 1));
      if (paths == NULL ||
          !joinPath(paths, PATH_MAX + 1, source, item->d_name) ||
          !joinPath(paths + PATH_MAX + 1, PATH_MAX + 1, destination,
                    item->d_name) ||
          verifyTree(paths, paths + PATH_MAX + 1, depth + 1, progress) != 0) {
        result = -1;
        free(paths);
        break;
      }
      free(paths);
    }
    if (closedir(directory) < 0) result = -1;
    return result;
  }
  if (!S_ISREG(sourceInfo.st_mode) || !S_ISREG(destinationInfo.st_mode) ||
      sourceInfo.st_size != destinationInfo.st_size)
    return -1;
  int sourceFd = open(source, O_RDONLY);
  int destinationFd = open(destination, O_RDONLY);
  if (sourceFd < 0 || destinationFd < 0) {
    if (sourceFd >= 0)
      close(sourceFd);
    if (destinationFd >= 0)
      close(destinationFd);
    return -1;
  }
  char *buffers = malloc(2 * COPY_BUFFER_SIZE);
  int result = buffers == NULL ? -1 : 0;
  uint64_t verifiedBytes = 0;
  while (result == 0 && !copyCancelled(progress)) {
    int count = read(sourceFd, buffers, COPY_BUFFER_SIZE);
    if (count < 0) {
      result = -1;
      break;
    }
    if (count == 0)
      break;
    int received = 0;
    while (received < count) {
      int chunk = read(destinationFd, buffers + COPY_BUFFER_SIZE + received,
                       count - received);
      if (chunk <= 0) {
        result = -1;
        break;
      }
      received += chunk;
    }
    if (result == 0) {
      if (memcmp(buffers, buffers + COPY_BUFFER_SIZE, count))
        result = -1;
      else
        verifiedBytes += count;
    }
  }
  if (progress->cancelled || verifiedBytes != (uint64_t)sourceInfo.st_size)
    result = -1;
  free(buffers);
  if (close(sourceFd)) result = -1;
  if (close(destinationFd)) result = -1;
  return result;
}

// Removes temporary trees, replaced-item backups, or a verified move source.
static int removeCopyTree(const char *path, int depth) {
  struct stat info;
  if (depth > COPY_MAX_DEPTH || stat(path, &info) != 0)
    return -1;
  if (!S_ISDIR(info.st_mode))
    return unlink(path);
  DIR *directory = opendir(path);
  if (directory == NULL)
    return -1;
  struct dirent *item;
  int result = 0;
  while (!result) {
    errno = 0;
    item = readdir(directory);
    if (!item) {
      if (errno) result = -1;
      break;
    }
    char *child;
    if (!strcmp(item->d_name, ".") || !strcmp(item->d_name, ".."))
      continue;
    child = malloc(PATH_MAX + 1);
    if (child == NULL || !joinPath(child, PATH_MAX + 1, path, item->d_name) ||
        removeCopyTree(child, depth + 1) != 0)
      result = -1;
    free(child);
  }
  if (closedir(directory) < 0) result = -1;
  if (result == 0 && rmdir(path) != 0)
    result = -1;
  return result;
}

static int findCopyTempPath(const char *folder, const char *destination,
                            const char *extension, char *path, size_t capacity) {
  struct stat info;
  for (int index = 0; index < 100; index++) {
    char name[16];
    snprintf(name, sizeof(name), "LUNA%02d.%s", index, extension);
    if (!joinPath(path, capacity, folder, name))
      return 0;
    if (strcmp(path, destination) && stat(path, &info) != 0)
      return 1;
  }
  return 0;
}

static int findKeepBothPath(const char *folder, const char *name,
                            int isDirectory, char *path, size_t capacity) {
  const char *extension = isDirectory ? NULL : strrchr(name, '.');
  if (extension == name)
    extension = NULL;
  int stemLength = extension ? (int)(extension - name) : (int)strlen(name);
  struct stat info;
  for (int index = 2; index <= 99; index++) {
    char candidate[PATH_MAX + 1];
    int written = snprintf(candidate, sizeof(candidate), "%.*s (%d)%s",
                           stemLength, name, index,
                           extension == NULL ? "" : extension);
    if (written < 0 || (size_t)written >= sizeof(candidate) ||
        !joinPath(path, capacity, folder, candidate))
      return 0;
    if (stat(path, &info) != 0)
      return 1;
  }
  return 0;
}

static int conflictRow(int index, char *name, size_t nameSize,
                        char *detail, size_t detailSize,
                        void *context) {
  (void)context;
  snprintf(name, nameSize, "%s", index == 0 ? lunaText("Skip") :
           index == 1 ? lunaText("Keep Both") : lunaText("Replace"));
  detail[0] = '\0';
  (void)detailSize;
  return 1;
}

static int replaceConfirmRow(int index, char *name, size_t nameSize,
                              char *detail, size_t detailSize,
                              void *context) {
  (void)index;
  (void)context;
  (void)detailSize;
  snprintf(name, nameSize, lunaText("Replace existing item"));
  detail[0] = '\0';
  return 1;
}

static int chooseConflict(const char *name, int protectsSource,
                           int existingDirectory) {
  int selected = 0;
  int count = protectsSource ? 2 : 3;
  FileModal modal={.destructiveFrom=2};
  while (1) {
    drawFileManagerList(lunaText("Name conflict"), name,
        lunaText("The destination already contains this name."),
        count, selected, &modal, conflictRow, NULL,
        PROMPT_TWO(ICON_CROSS, lunaText("Choose"), ICON_CIRCLE, lunaText("Cancel")));
    int input = fileMenuInput(&modal.list);
    if (input & (PAD_CIRCLE | PAD_TRIANGLE))
      return -1;
    if (input & PAD_UP)
      selected = fileMenuMove(selected,count,-1);
    else if (input & PAD_DOWN)
      selected = fileMenuMove(selected,count,1);
    else if (input & PAD_CROSS) {
      if (selected != 2)
        return selected;
      FileModal confirm={.destructiveFrom=0};
      for(;;) {
        drawFileManagerList(lunaText("Confirm Replace"), name,
            existingDirectory ? lunaText("The existing folder and its contents will be removed.") :
                                lunaText("The existing file will be removed."),
            1, 0, &confirm, replaceConfirmRow, NULL,
            PROMPT_TWO(ICON_CROSS, lunaText("Replace"), ICON_CIRCLE, lunaText("Cancel")));
        int pressed=fileMenuInput(&confirm.list);
        if(pressed&(PAD_CIRCLE|PAD_TRIANGLE))return -1;
        if(pressed&PAD_CROSS)return 2;
      }
    }
  }
}

// Returns 1 if an old destination backup remains, -2 if rollback failed.
static int commitStagedCopy(const char *folder, const char *staging,
                            const char *destination, int replace) {
  struct stat info;
  if (replace && stat(destination, &info) == 0) {
    char backup[PATH_MAX + 1];
    if (!findCopyTempPath(folder, destination, "BAK", backup, sizeof(backup)) ||
        rename(destination, backup) != 0)
      return -1;
    if (rename(staging, destination) != 0)
      return rename(backup, destination) == 0 ? -1 : -2;
    return removeCopyTree(backup, 0) == 0 ? 0 : 1;
  }
  if (stat(destination, &info) == 0 || rename(staging, destination) != 0)
    return -1;
  return 0;
}


static void drawTransferReview(const BrowserRoot *roots, int rootCount,
                                const BrowserPane *browser, const CopyQueue *queue,
                                int move, uint64_t bytes) {
  int left = keepoutArea + 32, right = gsGlobal->Width - left;
  int top = 62, bottom = gsGlobal->Height - 28;
  int line = getFontLineHeight(), y = top + line + 32;
  char text[PATH_MAX + 160], fitted[PATH_MAX + 160];
  drawFileManagerModal(left, top, right, bottom,
                       move ? lunaText("Review move") : lunaText("Review copy"));
  fileManagerItemSummary(queue->count, 1, move, text, sizeof(text));
  drawTextWindow(left + 16, y, right - 16, y + line, 14,
                 FontMainColor, ALIGN_LEFT, text);
  y += line + 4;
  formatBytes(bytes, text, sizeof(text));
  fileManagerFitText(text, right - left - 32, fitted, sizeof(fitted), 0);
  drawTextWindow(left + 16, y, right - 16, y + line, 14,
                 HeaderTextColor, ALIGN_LEFT, fitted);
  y += line + 14;
  drawTextWindow(left + 16, y, right - 16, y + line, 14,
                 HeaderTextColor, ALIGN_LEFT, lunaText("Destination"));
  y += line + 6;
  snprintf(text, sizeof(text), "%s", roots[browser->root].label);
  fileManagerFitText(text, right - left - 32, fitted, sizeof(fitted), 0);
  uiMenuInkDraw(left+16,y,right-16,14,fitted,0,LUNA_INK_HEADING,1);
  y += line + 4;
  const char *relative = browser->path + strlen(roots[browser->root].path);
  while (*relative == '/') relative++;
  fileManagerFitText(*relative ? relative : "/", right - left - 32,
                     fitted, sizeof(fitted), 1);
  drawTextWindow(left + 16, y, right - 16, y + line, 14,
                 FontMainColor, ALIGN_LEFT, fitted);
  y += line + 12;
  const char *base = strrchr(queue->items[0].path, '/');
  snprintf(text, sizeof(text), "%s%s", base ? base + 1 : queue->items[0].path,
           queue->count > 1 ? " ..." : "");
  fileManagerFitText(text, right - left - 32, fitted, sizeof(fitted), 0);
  drawTextWindow(left + 16, y, right - 16, y + line, 14,
                 HeaderTextColor, ALIGN_LEFT, fitted);
  y += line + 8;
  drawTextWindow(left + 16, y, right - 16, bottom - line - 24, 14,
                 HeaderTextColor, ALIGN_LEFT, lunaText("Verify after copy. Ask before replacing."));
  drawFileManagerModalHelp(left, right, bottom, PROMPT_TWO(ICON_CROSS,
      move ? lunaText("Confirm move") : lunaText("Confirm copy"), ICON_CIRCLE, lunaText("Cancel")));
  presentBrowserFrame();
  (void)rootCount;
}

static void runCopyQueue(const BrowserRoot *roots, int rootCount,
                         BrowserPane *browser, CopyQueue *queue,
                         int trayCollapsed, int move,
                         char *status, size_t statusSize) {
  if (queue->count == 0) {
    snprintf(status, statusSize, lunaText("Mark items before copying."));
    return;
  }
  BrowserPane *destinationPane = browser;
  if (destinationPane->root < 0) {
    snprintf(status, statusSize, lunaText("Open the destination folder, then paste here."));
    return;
  }
  for (int index = 0; index < queue->count; index++) {
    const CopyItem *item = &queue->items[index];
    if (item->isDirectory && pathWithin(destinationPane->path, item->path)) {
      snprintf(status, statusSize, lunaText("Destination is inside a marked folder."));
      return;
    }
  }
  CopyProgress progress = {0};
  progress.roots = roots;
  progress.rootCount = rootCount;
  progress.browser = browser;
  progress.queue = queue;
  progress.trayCollapsed = trayCollapsed;
  progress.itemCount = queue->count;
  progress.lastDrawMs = uiNowMs();
  drawFileManagerFrame(roots, rootCount, browser, queue, trayCollapsed,
                       lunaText("Measuring selected files..."),
                       PROMPT_ONE(ICON_CIRCLE, lunaText("Cancel measurement")),
                       -1);
  for (int index = 0; index < queue->count; index++) {
    uint64_t before = progress.scannedBytes;
    if (measureTree(queue->items[index].path, 0, &progress) != 0) {
      snprintf(status, statusSize, progress.cancelled ?
               lunaText("Measurement cancelled. Queue kept.") :
               lunaText("Cannot read a queued item. Queue kept."));
      return;
    }
    queue->items[index].measuredBytes = progress.scannedBytes - before;
  }
  progress.totalBytes = progress.scannedBytes;
  drawTransferReview(roots, rootCount, browser, queue, move, progress.totalBytes);
  if (!(waitForInput(PAD_CROSS | PAD_CIRCLE | PAD_TRIANGLE) & PAD_CROSS)) {
    snprintf(status, statusSize, lunaText("Queue kept. %s cancelled."),
             move ? lunaText("Move") : lunaText("Copy"));
    return;
  }
  progress.startMs = uiNowMs();
  progress.lastDrawMs = 0;

  int completed = 0, skipped = 0, warnings = 0, index = 0, stopped = 0;
  while (index < queue->count) {
    const CopyItem *item = &queue->items[index];
    const char *basename = strrchr(item->path, '/');
    const char *name = basename == NULL ? item->path : basename + 1;
    char destination[PATH_MAX + 1], staging[PATH_MAX + 1];
    struct stat info;
    if (!joinPath(destination, sizeof(destination), destinationPane->path,
                  name)) {
      snprintf(status, statusSize, lunaText("%d completed; destination path too long."),
               completed);
      stopped = 1;
      break;
    }
    if (item->isDirectory &&
        pathWithin(destinationPane->path, item->path)) {
      snprintf(status, statusSize, lunaText("%d completed; choose another destination."),
               completed);
      stopped = 1;
      break;
    }
    int protectsSource = destinationContainsSource(queue, destination);
    int replace = 0;
    if (stat(destination, &info) == 0) {
      int choice = chooseConflict(name, protectsSource, S_ISDIR(info.st_mode));
      if (choice < 0) {
        snprintf(status, statusSize, lunaText("%d completed; queue kept."), completed);
        stopped = 1;
        break;
      }
      if (choice == 0) {
        progress.totalBytes -= item->measuredBytes;
        skipped++;
        index++;
        continue;
      }
      if (choice == 1 &&
          !findKeepBothPath(destinationPane->path, name, item->isDirectory,
                            destination, sizeof(destination))) {
        snprintf(status, statusSize, lunaText("No available name for Keep Both."));
        stopped = 1;
        break;
      }
      replace = choice == 2;
    } else if (protectsSource) {
      snprintf(status, statusSize, lunaText("Cannot use the source as its destination."));
      stopped = 1;
      break;
    }
    if (!findCopyTempPath(destinationPane->path, destination, "TMP", staging,
                          sizeof(staging))) {
      snprintf(status, statusSize, lunaText("No temporary name on destination drive."));
      stopped = 1;
      break;
    }
    progress.itemIndex = completed + skipped + 1;
    showCopyProgress(&progress, name, 1);
    int result = copyTree(item->path, staging, 0, &progress);
    int verificationFailed = 0;
    if (result == 0) {
      drawFileManagerFrame(roots, rootCount, browser, queue, trayCollapsed, lunaText("Verifying copied data..."),
                           PROMPT_ONE(ICON_CIRCLE, lunaText("Cancel verification")), -1);
      result = verifyTree(item->path, staging, 0, &progress);
      verificationFailed = result != 0;
    }
    if (result == 0)
      result = commitStagedCopy(destinationPane->path, staging,
                                destination, replace);
    if (result < 0) {
      int cleanup = stat(staging, &info) == 0 ? removeCopyTree(staging, 0) : 0;
      if (result == -2)
        snprintf(status, statusSize,
                 lunaText("Replace rollback failed; check LUNAxx.BAK and LUNAxx.TMP."));
      else if (cleanup != 0)
        snprintf(status, statusSize, lunaText("Check LUNAxx.TMP; queue kept."));
      else
        snprintf(status, statusSize, lunaText("%d completed; %s. Queue kept."),
                 completed, progress.cancelled ? lunaText("cancelled") :
                 verificationFailed ? lunaText("verification failed") : lunaText("copy failed"));
      stopped = 1;
      break;
    }
    if (result == 1)
      warnings++;
    if (move && removeCopyTree(item->path, 0) != 0)
      warnings++;
    completed++;
    queueRemove(queue, index);
  }
  if (!stopped && warnings > 0)
    snprintf(status, statusSize,
             lunaText("%d completed; inspect source or LUNAxx.BAK for %d warnings."),
             completed, warnings);
  else if (!stopped && skipped > 0)
    snprintf(status, statusSize, lunaText("%s %d; skipped %d (still marked)."),
             move ? lunaText("Moved and verified") : lunaText("Copied and verified"), completed, skipped);
  else if (!stopped)
    snprintf(status, statusSize, lunaText("%s %d items (%llu MiB, %d files)."),
             move ? lunaText("Moved and verified") : lunaText("Copied and verified"), completed,
             (unsigned long long)(progress.bytes / 1048576), progress.files);
  if (completed > 0) {
    if (browser->root >= 0) selectPaneEntry(browser, NULL);
  }
}

static int queueRow(int index, char *name, size_t nameSize,
                    char *detail, size_t detailSize, void *context) {
  const CopyQueue *queue = context;
  const char *path = queue->items[index].path;
  const char *base = strrchr(path, '/');
  snprintf(name, nameSize, "%s%s", base ? base + 1 : path,
           queue->items[index].isDirectory ? "/" : "");
  snprintf(detail, detailSize, "%s", path);
  return 1;
}

static void reviewQueue(CopyQueue *queue) {
  int selected = 0;
  FileModal modal={.destructiveFrom=-1};
  while (queue->count > 0) {
    char status[96];
    snprintf(status, sizeof(status), lunaText("%d items queued. Square removes the highlighted mark."), queue->count);
    drawFileManagerList(lunaText("Review tray"), queue->items[selected].path,
        status, queue->count, selected, &modal, queueRow, queue,
        PROMPT_TWO(ICON_SQUARE, lunaText("Unmark"), ICON_CIRCLE, lunaText("Back")));
    int input = fileMenuInput(&modal.list);
    if (input & (PAD_CIRCLE | PAD_TRIANGLE)) return;
    if (input & PAD_UP) selected = fileMenuMove(selected,queue->count,-1);
    else if (input & PAD_DOWN) selected = fileMenuMove(selected,queue->count,1);
    else if (input & PAD_SQUARE) {
      queueRemove(queue, selected);
      if (selected >= queue->count) selected = queue->count - 1;
    }
  }
}

// Returns 1 on success, 0 for an overlapping mark, -1 for capacity/allocation.
static int markEntry(const BrowserPane *pane, CopyQueue *queue,
                      int index, int toggle) {
  BrowserEntry *entry = browserPaneEntry(pane, index);
  char path[PATH_MAX + 1];
  if (!entry || !joinPath(path, sizeof(path), pane->path, entry->name)) return -1;
  int marked = queueFind(queue, path);
  if (marked >= 0) {
    if (toggle) queueRemove(queue, marked);
    return 1;
  }
  for (int i = 0; i < queue->count; i++)
    if (pathWithin(path, queue->items[i].path) || pathWithin(queue->items[i].path, path)) return 0;
  if (queue->count >= COPY_MAX_QUEUE) return -1;
  char *copy = strdup(path);
  if (!copy) return -1;
  queue->items[queue->count++] = (CopyItem){copy, entry->isDirectory, 0};
  fileManagerScene.window.markCount = 0;
  return 1;
}

static int confirmTrayReplacement(const CopyQueue *queue, const char *path) {
  if (!queue->count || (queue->count == 1 && queueFind(queue, path) == 0)) return 1;
  drawFileManagerList(lunaText("Replace tray?"), path,
      lunaText("Replace the current selection with this item? Files will not be deleted."),
      0, 0, NULL, NULL, NULL,
      PROMPT_TWO(ICON_CROSS, lunaText("Replace"), ICON_CIRCLE, lunaText("Keep tray")));
  int input = waitForInput(PAD_CROSS | PAD_CIRCLE | PAD_TRIANGLE);
  return !(input & (PAD_CIRCLE | PAD_TRIANGLE)) && (input & PAD_CROSS);
}

static void markListed(const BrowserPane *pane, CopyQueue *queue,
                        int invert, char *status, size_t statusSize) {
  CopyQueue trial = {0};
  for (int i = 0; i < queue->count; i++) {
    trial.items[i] = queue->items[i];
    trial.items[i].path = strdup(queue->items[i].path);
    if (!trial.items[i].path) goto full;
    trial.count++;
  }
  if (invert) {
    // Free space for new marks before adding any, even when the tray is full.
    for (int i = 0; i < pane->visibleCount; i++) {
      char path[PATH_MAX + 1];
      if (!joinPath(path, sizeof(path), pane->path, browserPaneEntry(pane, i)->name)) goto full;
      int marked = queueFind(&trial, path);
      if (marked >= 0) queueRemove(&trial, marked);
    }
  }
  for (int i = 0; i < pane->visibleCount; i++) {
    if (invert) {
      char path[PATH_MAX + 1];
      if (!joinPath(path, sizeof(path), pane->path, browserPaneEntry(pane, i)->name)) goto full;
      if (queueFind(queue, path) >= 0) continue;
    }
    if (markEntry(pane, &trial, i, 0) < 0) goto full;
  }
  queueClear(queue);
  *queue = trial;
  snprintf(status, statusSize, lunaText("%d items queued."), queue->count);
  return;
full:
  queueClear(&trial);
  snprintf(status, statusSize, "%s", lunaText("Selection exceeds queue or memory limits. Existing marks kept."));
}

static int deleteProgress(const char *path, void *context) {
  CopyProgress *progress = context;
  if (copyCancelled(progress)) return 1;
  uint32_t now = uiNowMs();
  if (now - progress->lastDrawMs >= 100) {
    const char *base = strrchr(path, '/');
    char status[160];
    snprintf(status, sizeof(status), lunaText("Deleting %d/%d: %s"),
        progress->itemIndex, progress->itemCount, base ? base + 1 : path);
    drawFileManagerFrame(progress->roots, progress->rootCount, progress->browser,
        progress->queue, progress->trayCollapsed, status,
        PROMPT_ONE(ICON_CIRCLE, lunaText("Stop deletion")), -1);
    progress->lastDrawMs = now;
  }
  return 0;
}

static void deleteItems(const BrowserRoot *roots, int rootCount,
                        BrowserPane *browser, CopyQueue *queue,
                        int trayCollapsed, int marked, char *status, size_t statusSize) {
  CopyQueue single = {0};
  CopyQueue *items = marked ? queue : &single;
  if (!marked) {
    if (browser->root < 0 || !browser->visibleCount ||
        markEntry(browser, &single, browser->selected, 0) != 1) return;
  }
  if (!items->count) return;
  int selected = 0, confirmed = 0;
  FileModal modal={.destructiveFrom=0};
  while (1) {
    snprintf(status, statusSize, lunaText("Permanently delete %d items? This cannot be undone."), items->count);
    drawFileManagerList(lunaText("Delete items"), items->items[selected].path,
        status, items->count, selected, &modal, queueRow, items,
        PROMPT_TWO(ICON_CROSS, lunaText("Delete permanently"), ICON_CIRCLE, lunaText("Cancel")));
    int input = fileMenuInput(&modal.list);
    if (input & (PAD_CIRCLE | PAD_TRIANGLE)) break;
    if (input & PAD_UP) selected = fileMenuMove(selected,items->count,-1);
    else if (input & PAD_DOWN) selected = fileMenuMove(selected,items->count,1);
    else if (input & PAD_CROSS) { confirmed = 1; break; }
  }
  if (!confirmed) {
    snprintf(status, statusSize, "%s", lunaText("Deletion cancelled. Nothing removed."));
    queueClear(&single);
    return;
  }
  // Stop the current directory enumerator before modifying its contents.
  browserPaneStop(browser);
  CopyProgress progress = {0};
  progress.roots = roots; progress.rootCount = rootCount;
  progress.browser = browser; progress.queue = queue;
  progress.trayCollapsed = trayCollapsed;
  progress.itemCount = items->count;
  int completed = 0, result = 0;
  while (items->count > 0) {
    const char *path = items->items[0].path;
    const char *root = NULL;
    for (int i = 0; i < rootCount; i++)
      if (pathWithin(path, roots[i].path)) { root = roots[i].path; break; }
    progress.itemIndex = completed + 1;
    result = root ? browserDeleteTree(path, root, deleteProgress, &progress) : -1;
    if (result) break;
    // Deleting one row also invalidates queued parents or descendants of it.
    if (!marked) for (int i = 0; i < queue->count;)
      if (pathWithin(queue->items[i].path, path) || pathWithin(path, queue->items[i].path))
        queueRemove(queue, i);
      else i++;
    queueRemove(items, 0);
    completed++;
  }
  if (result)
    snprintf(status, statusSize, lunaText("Deleted %d items; stopped. Some contents may already be removed."), completed);
  else
    snprintf(status, statusSize, lunaText("Deleted %d items."), completed);
  if (browser->root >= 0) selectPaneEntry(browser, NULL);
  queueClear(&single);
}

typedef struct {
  const char *path;
  uint32_t lastDraw;
  int application;
} FileOpenProgress;

static int drawFileOpenProgress(size_t completed, size_t total, void *context) {
  FileOpenProgress *progress = context;
  if (readInput() & PAD_CIRCLE) return 1;
  uint32_t now = uiNowMs();
  if (progress->lastDraw && now - progress->lastDraw < 150) return 0;
  progress->lastDraw = now;
  char status[96];
  if (progress->application)
    snprintf(status, sizeof(status), lunaText("Preparing application... %u%%"),
        total ? (unsigned)((uint64_t)completed * 100 / total) : 0);
  else snprintf(status, sizeof(status), "%s", lunaText("Reading text file..."));
  drawBrowserFrameSelected(lunaText("File Explorer"), progress->path, status,
      PROMPT_ONE(ICON_CIRCLE, lunaText("Cancel")), 0, 0, NULL, NULL, NULL);
  return 0;
}

static int textReadCancelled(void *context) {
  return drawFileOpenProgress(0, 0, context);
}

static int textGlyphWidth(const char *glyph, void *context) {
  (void)context;
  return (int)getLineWidth(glyph);
}

static void viewTextFile(const char *path, char *status, size_t statusSize) {
  LunaTextFile file = {0};
  FileOpenProgress progress = {.path = path};
  const char *error = lunaTextFileRead(path, &file, textReadCancelled, &progress);
  int left = keepoutArea + 24, right = gsGlobal->Width - left;
  if (!error) error = lunaTextFileLayout(&file, right - left - 20, textGlyphWidth, NULL);
  if (error) {
    snprintf(status, statusSize, "%s", lunaText(error));
    lunaTextFileFree(&file);
    return;
  }
  int lineHeight = getFontLineHeight();
  int top = 111, bottom = gsGlobal->Height - footerHeight - lineHeight;
  int visible = (bottom - top) / lineHeight;
  if (visible < 1) visible = 1;
  int first = 0;
  BrowserSelector scrolling={0};
  fileMenuResume(&scrolling);
  while (1) {
    char position[120];
    gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
    drawBrowserSheet(1);
    fileMenuHeading(left,22,right,lunaText("Text viewer"));
    drawTextWindow(left + 8, 73, right - 8, 100, 0, HeaderTextColor,
                   ALIGN_LEFT, path);
    for (int row = 0; row < visible && (uint32_t)(first + row) < file.rowCount; row++) {
      char text[LUNA_TEXT_ROW_BYTES + 1];
      lunaTextFileRow(&file, (uint32_t)(first + row), text, sizeof(text));
      drawTextWindow(left + 10, top + row * lineHeight, right - 10,
          top + (row + 1) * lineHeight, 0, FontMainColor, ALIGN_LEFT, text);
    }
    snprintf(position, sizeof(position), lunaText("Line %u  Row %u/%u  %s"),
        file.rows[first].line, (unsigned)first + 1, file.rowCount,
        file.partial ? lunaText("Limited preview") : lunaText("Read only"));
    drawTextWindow(left + 8, bottom, right - 8, bottom + lineHeight,
        0, HeaderTextColor, ALIGN_LEFT, position);
    const ButtonPrompt controls[] = {
        {ICON_DPAD, lunaText("Scroll")}, {ICON_L1, lunaText("Page up")},
        {ICON_R1, lunaText("Page down")}, {ICON_CIRCLE, lunaText("Back")}};
    drawMenuPromptBar(&fileFooterTransitions[3],left + 8, gsGlobal->Height - footerHeight, right - 8,
        gsGlobal->Height - 8, 0, FooterTextColor, (PromptBar){NULL, controls, 4},1);
    presentBrowserFrame();
    int input = fileMenuInput(&scrolling);
    if (input & (PAD_CIRCLE | PAD_TRIANGLE)) break;
    if (input & PAD_UP) first--;
    else if (input & PAD_DOWN) first++;
    else if (input & (PAD_L1 | PAD_L2)) first -= visible;
    else if (input & (PAD_R1 | PAD_R2)) first += visible;
    else if (input & PAD_SELECT) first = 0;
    else if (input & PAD_START) first = (int)file.rowCount - visible;
    int last = file.rowCount > (uint32_t)visible ? (int)file.rowCount - visible : 0;
    if (first < 0) first = 0;
    if (first > last) first = last;
  }
  lunaTextFileFree(&file);
  status[0] = '\0';
}

static void openPaneFile(const BrowserPane *pane, int forceText,
                          char *status, size_t statusSize) {
  const BrowserEntry *entry = browserPaneEntry(pane, pane->selected);
  char path[PATH_MAX + 1];
  if (!entry || entry->isDirectory ||
      !joinPath(path, sizeof(path), pane->path, entry->name)) return;
  LunaFileKind kind = lunaFileKind(entry->name);
  if (forceText || kind == LUNA_FILE_TEXT) {
    viewTextFile(path, status, statusSize);
  } else if (kind == LUNA_FILE_ELF) {
    drawFileManagerList(lunaText("Launch ELF"), entry->name,
        lunaText("Launch this application and leave LUNA?"), 0, 0, NULL, NULL, NULL,
        PROMPT_TWO(ICON_CROSS, lunaText("Launch"), ICON_CIRCLE, lunaText("Cancel")));
    if (!(waitForInput(PAD_CROSS | PAD_CIRCLE | PAD_TRIANGLE) & PAD_CROSS)) return;
    FileOpenProgress progress = {.path = path, .application = 1};
    const char *error = lunaHomebrewPrepare(path, drawFileOpenProgress, &progress);
    if (error) snprintf(status, statusSize, "%s", lunaText(error));
    else lunaHomebrewExecute();
  }
}

static void uiFileManagerLoop(void) {
  BrowserRoot *roots = calloc(BROWSER_MAX_ROOTS, sizeof(*roots));
  BrowserPane *browser = calloc(1, sizeof(*browser));
  if (!roots || !browser) { free(roots); free(browser); return; }
  browser->root = -1;
  int rootCount = collectRoots(roots);
  CopyQueue queue = {0};
  int trayCollapsed = 1, queuedMove = 0;
  fileManagerScene.roots = roots;
  fileManagerScene.rootCount = rootCount;
  fileManagerScene.browser = browser;
  fileManagerScene.queue = &queue;
  fileManagerScene.trayCollapsed = &trayCollapsed;
  fileManagerScene.move = &queuedMove;
  memset(&fileManagerTray, 0, sizeof(fileManagerTray));
  FileMenuWindow *window=&fileManagerScene.window;
  fileMenuSwitch(window,0);
  char status[160];
  status[0] = '\0';
  while (1) {
    BrowserPane *pane = browser;
    if (pane->root >= 0) fileMenuStep(window,pane);
    if (!strcmp(status, lunaText("Loading details for sorting; folders first.")) &&
        !pane->scanning && pane->metadataNext > pane->count) status[0] = '\0';
    drawFileManagerFrame(roots, rootCount, browser, &queue, trayCollapsed, status, (PromptBar){0}, -1);
    int input=fileMenuInput(&window->list);
    if (input & (PAD_UP | PAD_DOWN | PAD_CIRCLE)) status[0] = '\0';
    if ((input & PAD_CIRCLE) && pane->root < 0) break;
    if (!queue.count) queuedMove = 0;
    if (input & PAD_R1) {
      if (queue.count) trayCollapsed = !trayCollapsed;
      continue;
    }
    if (input & PAD_L1) {
      fileMenuRoots(window,pane);
      status[0] = '\0';
      continue;
    }
    if (input & (PAD_TRIANGLE | PAD_R2)) {
      int action = chooseFileAction(pane, &queue, (input & PAD_R2) != 0);
      if (action == FILE_ACTION_COPY_ITEM || action == FILE_ACTION_MOVE_ITEM) {
        CopyQueue single = {0};
        if (markEntry(pane, &single, pane->selected, 0) == 1) {
          if (!confirmTrayReplacement(&queue, single.items[0].path)) {
            queueClear(&single);
            fileMenuResume(&window->list);
            continue;
          }
          queueClear(&queue);
          queue = single;
          queuedMove = action == FILE_ACTION_MOVE_ITEM;
          trayCollapsed = 1;
          snprintf(status, sizeof(status), "%s", lunaText("Open a destination folder, then press Start."));
        } else snprintf(status, sizeof(status), "%s", lunaText("Could not select this item."));
      } else if (action == FILE_ACTION_COPY_MARKED || action == FILE_ACTION_MOVE_MARKED) {
        queuedMove = action == FILE_ACTION_MOVE_MARKED;
        trayCollapsed = 1;
        snprintf(status, sizeof(status), "%s", lunaText("Open a destination folder, then press Start."));
      } else if (action == FILE_ACTION_CLEAR_QUEUE) {
        queueClear(&queue);
        queuedMove = 0;
        snprintf(status, sizeof(status), "%s", lunaText("Tray cleared."));
      } else if (action == FILE_ACTION_DETAILS || action == FILE_ACTION_FOLDER_DETAILS)
        showFileDetails(roots, rootCount, pane, action == FILE_ACTION_FOLDER_DETAILS);
      else if (action == FILE_ACTION_ADD_APP) {
        BrowserEntry *entry=browserPaneEntry(pane,pane->selected);
        char path[PATH_MAX+1];
        if(entry && snprintf(path,sizeof(path),"%s/%s",pane->path,entry->name)<(int)sizeof(path))
          addAppShortcut(path,status,sizeof(status));
      } else if (action == FILE_ACTION_VIEW_TEXT || action == FILE_ACTION_LAUNCH_ELF)
        openPaneFile(pane, action == FILE_ACTION_VIEW_TEXT, status, sizeof(status));
      else if (action == FILE_ACTION_RENAME)
        renamePaneEntry(pane, roots, &queue, status, sizeof(status));
      else if (action == FILE_ACTION_NEW_FOLDER)
        createPaneFolder(pane, roots, status, sizeof(status));
      else if (action == FILE_ACTION_MOVE || action == FILE_ACTION_COPY)
        runCopyQueue(roots, rootCount, browser, &queue, trayCollapsed, action == FILE_ACTION_MOVE, status, sizeof(status));
      else if (action == FILE_ACTION_QUEUE) reviewQueue(&queue);
      else if (action == FILE_ACTION_DELETE || action == FILE_ACTION_DELETE_MARKED)
        deleteItems(roots, rootCount, browser, &queue, trayCollapsed,
                    action == FILE_ACTION_DELETE_MARKED, status, sizeof(status));
      else if (action == FILE_ACTION_REFRESH) {
        if (!browserPaneRefresh(pane, NULL))
          snprintf(status, sizeof(status), "%s", lunaText("Could not open this folder."));
        else fileMenuSwitch(window,window->list.first);
      } else if (action == FILE_ACTION_FILTER) {
        char filter[BROWSER_FILTER_MAX + 1];
        snprintf(filter, sizeof(filter), "%s", pane->filter);
        if (editBrowserText(lunaText("Filter names"), filter, sizeof(filter), BROWSER_FILTER_MAX, 1)) {
          browserPaneFilter(pane, filter);
          fileMenuSwitch(window,0);
          status[0] = '\0';
        }
      } else if (action == FILE_ACTION_CLEAR_FILTER) {
        browserPaneFilter(pane,"");
        fileMenuSwitch(window,0);
      } else if (action >= FILE_ACTION_SORT_NAME && action <= FILE_ACTION_SORT_DATE) {
        browserPaneSort(pane, (BrowserSort)(action - FILE_ACTION_SORT_NAME));
        window->markCount = 0;
        snprintf(status, sizeof(status), "%s", action == FILE_ACTION_SORT_NAME ?
            lunaText("Sorted by name; folders first.") :
            lunaText("Loading details for sorting; folders first."));
      } else if (action == FILE_ACTION_MARK_ALL || action == FILE_ACTION_INVERT) {
        markListed(pane, &queue, action == FILE_ACTION_INVERT, status, sizeof(status));
      }
      fileMenuResume(&window->list);
      if (action != FILE_ACTION_OPEN) continue;
      input = PAD_CROSS;
    }
    if (input & PAD_CIRCLE) {
      if (pane->root >= 0) {
        if (!strcmp(pane->path, roots[pane->root].path)) {
          fileMenuRoots(window,pane);
        } else if (!fileMenuUp(window,pane,roots[pane->root].path))
          snprintf(status, sizeof(status), "%s", lunaText("Could not open this folder."));
      }
    } else if (input & (PAD_UP | PAD_DOWN)) {
      int total = pane->root < 0 ? rootCount : pane->visibleCount;
      int *focus = pane->root < 0 ? &pane->rootSelected : &pane->selected;
      int step=window->list.held&PAD_L2?fileManagerLayout().visible:1;
      *focus=fileMenuMove(*focus,total,input&PAD_UP?-step:step);
      window->restore=0;
      pane->restoreName[0] = '\0';
    } else if (input & PAD_CROSS) {
      if (pane->root < 0 && rootCount > 0) {
        if (fileMenuOpen(window,pane,roots)) {
          status[0] = '\0';
        } else snprintf(status, sizeof(status), "%s", lunaText("Could not open this device."));
      } else {
        BrowserEntry *entry = browserPaneEntry(pane, pane->selected);
        if (entry && entry->isDirectory) {
          if (!fileMenuEnter(window,pane,entry->name))
            snprintf(status, sizeof(status), "%s", lunaText("Could not open this folder."));
          else status[0] = '\0';
        } else if (entry) {
          if (lunaFileKind(entry->name) == LUNA_FILE_OTHER) showFileDetails(roots, rootCount, pane, 0);
          else openPaneFile(pane, 0, status, sizeof(status));
          fileMenuResume(&window->list);
        }
      }
    } else if (input & PAD_SQUARE) {
      if (pane->root < 0 || !pane->visibleCount) {
        snprintf(status, sizeof(status), "%s", lunaText("Open a folder and select an item to mark."));
      } else {
        int result = markEntry(pane, &queue, pane->selected, 1);
        if (result == 1) status[0] = '\0';
        else snprintf(status, sizeof(status), "%s", result == 0 ?
            lunaText("A parent or child is already marked.") :
            lunaText("Selection exceeds queue or memory limits. Existing marks kept."));
      }
    } else if (input & PAD_SELECT) {
      if (!queue.count) continue;
      snprintf(status, sizeof(status), lunaText("Clear all %d marked items?"), queue.count);
      drawFileManagerList(lunaText("Clear tray"), "", status, 0, 0, NULL, NULL, NULL,
          PROMPT_TWO(ICON_CROSS, lunaText("Clear tray"), ICON_CIRCLE, lunaText("Keep tray")));
      if (waitForInput(PAD_CROSS | PAD_CIRCLE | PAD_TRIANGLE) & PAD_CROSS) {
        queueClear(&queue);
        snprintf(status, sizeof(status), "%s", lunaText("Tray cleared."));
      } else snprintf(status, sizeof(status), "%s", lunaText("Queue kept."));
      fileMenuResume(&window->list);
    } else if (input & PAD_START) {
      runCopyQueue(roots, rootCount, browser, &queue, trayCollapsed,
                   queuedMove, status, sizeof(status));
      fileMenuResume(&window->list);
    }
  }
  memset(&fileManagerScene, 0, sizeof(fileManagerScene));
  queueClear(&queue);
  browserPaneDestroy(browser);
  free(browser);
  free(roots);
}

#include "apps_menu.inc"
#include "vmc_common.inc"

int uiConfirmClearCheats(const char *gameName) {
  static const char *const actions[] = {"Cancel", "Clear selections"};
  return ps1Action("Cheats", gameName, "Clear all selected cheats for this game?",
                   actions, 2, 0) == 1;
}

#ifdef LUNA_ENABLE_PSXCORE
#include "ps1_vmc.inc"
#include "ps1_discs.inc"
#endif
#include "vmc_manager.inc"

enum {
  STORAGE_MMCE_MODE_ROW = 5,
  STORAGE_MMCE_CARD_ROW,
  STORAGE_MMCE_CHANNEL_ROW,
  STORAGE_IP_ROW = STORAGE_SOURCE_COUNT + 3,
  STORAGE_APPLY_ROW,
  STORAGE_RESCAN_ROW,
  STORAGE_MENU_ROWS
};
// Menu order is independent of the stored mode values.
static const struct {
  unsigned char mode;
  const char *label;
} storageMmceChoices[] = {
  {MMCE_DISABLED, "Disabled"},
  {MMCE_PER_GAME, "Per Game"},
  {MMCE_SHARED, "Shared"}
};
enum { STORAGE_MMCE_CHOICES = sizeof(storageMmceChoices) / sizeof(storageMmceChoices[0]) };
static int storageMmceChoice(unsigned char mode) {
  for (int i = 0; i < STORAGE_MMCE_CHOICES; ++i)
    if (storageMmceChoices[i].mode == mode) return i;
  return 0;
}
static int storageRowCount(const StorageSettings *settings) {
  return STORAGE_MENU_ROWS - (settings->mmceMode == MMCE_SHARED ? 0 : 2);
}
static int storageRowId(const StorageSettings *settings, int index) {
  return index + (index > STORAGE_MMCE_MODE_ROW && settings->mmceMode != MMCE_SHARED ? 2 : 0);
}
static int storageSourceForRow(int row) {
  if (row >= STORAGE_MMCE_MODE_ROW && row <= STORAGE_MMCE_CHANNEL_ROW) return -1;
  int source = row - (row > STORAGE_MMCE_CHANNEL_ROW ? 3 : 0);
  return source >= 0 && source < STORAGE_SOURCE_COUNT ? source : -1;
}
static int storageRow(int index, char *name, size_t nameSize,
                      char *detail, size_t detailSize, void *context) {
  StorageSettings *settings = context;
  index = storageRowId(settings, index);
  int source = storageSourceForRow(index);
  if (index == STORAGE_MMCE_MODE_ROW) {
    int choice = storageMmceChoice(settings->mmceMode);
    snprintf(name, nameSize, "%s", lunaText("MMCE Memory Card Switching"));
    snprintf(detail, detailSize, "%s", lunaText(storageMmceChoices[choice].label));
  } else if (index == STORAGE_MMCE_CARD_ROW || index == STORAGE_MMCE_CHANNEL_ROW) {
    int card = index == STORAGE_MMCE_CARD_ROW;
    snprintf(name, nameSize, "%s", lunaText(card ? "Shared Card Number" : "Shared Card Channel"));
    unsigned value = card ? settings->mmceCard : settings->mmceChannel;
    if (value) snprintf(detail, detailSize, "%u", value);
    else snprintf(detail, detailSize, "%s", lunaText("Invalid"));
  } else if (source >= 0) {
    ModeType mode = storageSourceMode(source);
    snprintf(name, nameSize, "%s", storageSourceName(source));
    if (!(settings->enabled & mode)) snprintf(detail, detailSize, lunaText("Disabled"));
    else if (!(STORAGE_SETTINGS.enabled & mode)) snprintf(detail, detailSize, lunaText("Pending scan"));
    else if (STORAGE_STATUS[source].incomplete ||
             (STORAGE_STATUS[source].error && STORAGE_STATUS[source].games))
      snprintf(detail, detailSize, lunaText("Incomplete - %d games"), STORAGE_STATUS[source].games);
    else if (STORAGE_STATUS[source].error) snprintf(detail, detailSize, lunaText("Scan failed"));
    else if (!STORAGE_STATUS[source].devices) snprintf(detail, detailSize, lunaText("No device found"));
    else snprintf(detail, detailSize, lunaText("Ready - %d games"), STORAGE_STATUS[source].games);
  } else {
    snprintf(name, nameSize, "%s", index == STORAGE_IP_ROW ? lunaText("UDPFS console IP address") :
             index == STORAGE_APPLY_ROW ? lunaText("Apply changes & scan") : lunaText("Rescan all enabled devices"));
    snprintf(detail, detailSize, "%s", index == STORAGE_IP_ROW ?
             (settings->ip[0] ? settings->ip : lunaText("Use IPCONFIG.DAT")) : "");
  }
  return 1;
}

typedef struct {
  StorageSettings settings;
  char status[160];
  int selected;
  const char *labels[STORAGE_MENU_ROWS];
  char lines[STORAGE_MENU_ROWS][48];
  char help[320];
} StorageEditor;

static void storageSubmenuBegin(void *context) {
  StorageEditor *editor = context;
  editor->settings = STORAGE_SETTINGS;
  editor->selected = 0;
  editor->status[0] = 0;
}

static const char *storageListHelp(void *context, int index) {
  StorageEditor *editor = context;
  return editor->help;
}

static void storageListFooter(void *context, float opacity) {
  StorageEditor *editor = context;
  int row = storageRowId(&editor->settings, editor->selected);
  ButtonPrompt prompts[3] = {{ICON_CROSS, lunaText("Select")}};
  int count = 1;
  if (storageSourceForRow(row) >= 0)
    prompts[count++] = (ButtonPrompt){ICON_SQUARE, lunaText("Rescan")};
  prompts[count++] = (ButtonPrompt){ICON_CIRCLE, lunaText("Back")};
  uiCubeSubmenuFooterDraw(&(PromptBar){NULL,prompts,count},opacity);
}

static int storageHasChanges(const StorageSettings *settings) {
  return settings->enabled != STORAGE_SETTINGS.enabled || strcmp(settings->ip, STORAGE_SETTINGS.ip) ||
         settings->mmceMode != STORAGE_SETTINGS.mmceMode ||
         settings->mmceCard != STORAGE_SETTINGS.mmceCard ||
         settings->mmceChannel != STORAGE_SETTINGS.mmceChannel;
}

// The standard hub has one text column. Keep toggles visible there and put
// the selected source's full name and live scan result below the list.
static int storageList(void *context, LunaCubeHub *hub) {
  StorageEditor *editor = context;
  StorageSettings *settings = &editor->settings;
  int count = storageRowCount(settings);
  for (int i = 0; i < count; i++) {
    int row = storageRowId(settings, i);
    int source = storageSourceForRow(row);
    char *line = editor->lines[i];
    size_t size = sizeof(editor->lines[i]);
    editor->labels[i] = line;
    if (source >= 0) {
      ModeType mode = storageSourceMode(source);
      const char *name = mode == MODE_ATA ? "HDD (exFAT)" : mode == MODE_HDL ? "HDD (APA/HDL)" :
                         mode == MODE_UDPFS ? "UDPFS" : storageSourceName(source);
      int enabled = (settings->enabled & mode) != 0;
      int warning = enabled && (STORAGE_SETTINGS.enabled & mode) &&
                    (STORAGE_STATUS[source].error || STORAGE_STATUS[source].incomplete);
      snprintf(line, size, "%s  %s%s", name, lunaText(enabled ? "On" : "Off"), warning ? " !" : "");
    } else if (row == STORAGE_MMCE_MODE_ROW) {
      int choice = storageMmceChoice(settings->mmceMode);
      snprintf(line, size, "%s  %s", lunaText("MMCE cards"), lunaText(storageMmceChoices[choice].label));
    } else if (row == STORAGE_MMCE_CARD_ROW || row == STORAGE_MMCE_CHANNEL_ROW) {
      int card = row == STORAGE_MMCE_CARD_ROW;
      unsigned value = card ? settings->mmceCard : settings->mmceChannel;
      snprintf(line, size, "%s  %u", lunaText(card ? "Card number" : "Channel"), value);
    } else {
      editor->labels[i] = lunaText(row == STORAGE_IP_ROW ? "UDPFS console IP" :
                                   row == STORAGE_APPLY_ROW ? "Apply changes & scan" : "Rescan all");
    }
  }
  int row = storageRowId(settings, editor->selected);
  char name[64], detail[64];
  storageRow(editor->selected, name, sizeof(name), detail, sizeof(detail), settings);
  const char *hint = editor->status;
  const char *problem = storageConfigProblem();
  if (problem && (!hint[0] || storageConfigError() == -EIO))
    hint = lunaText(problem);
  else if (row == STORAGE_MMCE_MODE_ROW && storageCardConflict(settings))
    hint = lunaText("For Shared, select Physical cards in Defaults.");
  else if (row == STORAGE_MMCE_MODE_ROW)
    hint = settings->mmceMode == MMCE_PER_GAME ?
        lunaText("Switch per game and restore the boot card on IGR.") :
        lunaText("Shared uses slot 1 for PS2 saves and requires IGR.");
  else if (row == STORAGE_MMCE_CARD_ROW || row == STORAGE_MMCE_CHANNEL_ROW)
    hint = lunaText("Left / Right to change. Use an existing PS2 card.");
  else if (!hint[0] && storageHasChanges(settings))
    hint = lunaText("Choose Apply changes & scan to save your selection.");
  else if (!hint[0] && storageSourceForRow(row) >= 0)
    hint = lunaText("Select a source to enable or disable it.");
  else if (!hint[0] && row == STORAGE_IP_ROW)
    hint = lunaText("Leave the address empty to use IPCONFIG.DAT.");
  // Give longer errors both lines, including failures reported by Apply.
  if (hint[0] && (!detail[0] || getLineDrawWidth(hint) > gsGlobal->Width * 576 / 640))
    snprintf(editor->help, sizeof(editor->help), "%s", hint);
  else
    snprintf(editor->help, sizeof(editor->help), "%s  %s%s%s", name, detail, hint[0] ? "\n" : "", hint);

  *hub = (LunaCubeHub){.title="Storage Devices", .labels=editor->labels, .count=count,
      .confirmRow=-1, .context=editor, .description=storageListHelp, .footer=storageListFooter,
      .logo=CUBE_LOGO_SETTINGS, .scrollable=1, .settingsLayout=1, .literalLabels=1};
  return editor->selected;
}

static int storageCheckCards(StorageEditor *editor) {
  StorageSettings *settings = &editor->settings;
  if (storageCardConflict(settings)) {
    snprintf(editor->status, sizeof(editor->status), "%s",
             lunaText("MMCE Shared needs physical PS2 cards. Select Physical cards in Defaults."));
    return 0;
  }
  if (settings->mmceMode != MMCE_SHARED || !vmcLibrary) return 1;
  Target *conflict = NULL;
  const char *previous = browserPageSection;
  uiFileManagerSetPageSection("System Configuration");
  ps1Busy("Checking PS2 memory cards...");
  int error = findPS2FileCardConflict(vmcLibrary, settings->enabled, &conflict);
  if (conflict || error) {
    static const char *const back[] = {"Back"};
    ps1Action("Storage Devices", conflict ? conflict->name : "",
              error ? "Cannot read game settings." :
              "MMCE Shared needs physical cards. Disable virtual cards in Game Options.", back, 1, 0);
  }
  uiFileManagerSetPageSection(previous);
  return !conflict && !error;
}

static int storageApply(StorageEditor *editor) {
  StorageSettings *settings = &editor->settings;
  char *status = editor->status;
  int rows = storageRowCount(settings);
  // Keep any validation or write error visible even when Back came from a card row.
  editor->selected = rows - 2;
  if (storageConfigError() == -EIO) return LUNA_CUBE_SUBMENU_STAY;
  if (!storageCheckCards(editor)) return LUNA_CUBE_SUBMENU_STAY;
  if (storageRequiredConflict(settings) || !storageValidSettings(settings)) {
    snprintf(status, sizeof(editor->status), lunaText("These device settings conflict with the startup device."));
    return LUNA_CUBE_SUBMENU_STAY;
  }
  if (storageNeedsRestart(settings)) {
    BrowserSelector confirmSelector = {.selected = -1};
    fileMenuResume(&confirmSelector);
    for (;;) {
      drawBrowserFrameSelected(lunaText("Restart storage drivers"), lunaText("Apply changes"),
                        lunaText("LUNA will reopen the library after restarting its drivers."),
                        PROMPT_TWO(ICON_CROSS, lunaText("Apply"), ICON_CIRCLE, lunaText("Cancel")),
                        rows, editor->selected, storageRow, settings, &confirmSelector);
      int input=fileMenuInput(&confirmSelector);
      if (input & PAD_CROSS) break;
      if (input & PAD_CIRCLE) return LUNA_CUBE_SUBMENU_STAY;
    }
  }
  if (storageSave(settings)) {
    snprintf(status, sizeof(editor->status), lunaText("Could not save storage.cfg beside LUNA. Changes were not applied."));
    return LUNA_CUBE_SUBMENU_STAY;
  }
  if (!storageRequest(settings, settings->enabled)) return LUNA_CUBE_SUBMENU_DONE;
  return LUNA_CUBE_SUBMENU_STAY;
}

static int storageSubmenuInput(void *context, int input) {
  StorageEditor *editor = context;
  StorageSettings *settings = &editor->settings;
  char *status = editor->status;
  int selected = editor->selected;
  int rows = storageRowCount(settings);
  int row = storageRowId(settings, selected);
  int source = storageSourceForRow(row);
  if (input & PAD_CIRCLE) {
    if (!storageHasChanges(settings)) return LUNA_CUBE_SUBMENU_BACK;
    static const char *const choices[] = {"Apply changes & scan", "Discard", "Continue editing"};
    const char *previous = browserPageSection;
    uiFileManagerSetPageSection("System Configuration");
    int choice = ps1Action("Storage Devices", lunaText("Unsaved storage changes"),
                           "", choices, 3, 2);
    uiFileManagerSetPageSection(previous);
    if (choice == 0) return storageApply(editor);
    if (choice == 1) return LUNA_CUBE_SUBMENU_BACK;
    return LUNA_CUBE_SUBMENU_STAY;
  }
  if (input & PAD_UP) {
    if (selected > 0) selected--;
  } else if (input & PAD_DOWN) {
    if (selected + 1 < rows) selected++;
  } else if ((input & (PAD_CROSS | PAD_LEFT | PAD_RIGHT)) &&
           row >= STORAGE_MMCE_MODE_ROW && row <= STORAGE_MMCE_CHANNEL_ROW) {
    int delta = (input & PAD_LEFT) ? -1 : 1;
    if (row == STORAGE_MMCE_MODE_ROW) {
      int choice = storageMmceChoice(settings->mmceMode);
      choice = (choice + STORAGE_MMCE_CHOICES + delta) % STORAGE_MMCE_CHOICES;
      settings->mmceMode = storageMmceChoices[choice].mode;
      if (!settings->mmceCard) settings->mmceCard = 1;
    } else {
      int card = row == STORAGE_MMCE_CARD_ROW;
      int limit = card ? MMCE_MAX_CARD : MMCE_MAX_CHANNEL;
      int value = (card ? settings->mmceCard : settings->mmceChannel) + delta;
      if (value > limit) value = 1;
      if (value < 1) value = limit;
      if (card) settings->mmceCard = value;
      else settings->mmceChannel = value;
    }
    snprintf(status, sizeof(editor->status), lunaText("Choose Apply changes & scan to save your selection."));
  } else if ((input & PAD_CROSS) && source >= 0) {
    StorageSettings before = *settings;
    ModeType mode = storageSourceMode(source);
    settings->enabled ^= mode;
    if ((settings->enabled & MODE_MX4SIO) && (settings->enabled & MODE_MMCE)) {
      settings->enabled &= ~(mode == MODE_MX4SIO ? MODE_MMCE : MODE_MX4SIO);
      snprintf(status, sizeof(editor->status), lunaText("MX4SIO and MMCE cannot be enabled together."));
    } else snprintf(status, sizeof(editor->status), lunaText("Choose Apply changes & scan to save your selection."));
    if (storageRequiredConflict(settings)) {
      *settings = before;
      snprintf(status, sizeof(editor->status), lunaText("This conflicts with the device LUNA was started from."));
    }
  } else if ((input & PAD_CROSS) && row == STORAGE_IP_ROW) {
    char ip[16];
    snprintf(ip, sizeof(ip), "%s", settings->ip);
    // The shared keyboard supports digits and dots; an empty value uses IPCONFIG.
    if (editFileName(lunaText("UDPFS console IP (empty uses IPCONFIG.DAT)"), ip, sizeof(ip), 15)) {
      if (storageValidIP(ip)) {
        strcpy(settings->ip, ip);
        snprintf(status, sizeof(editor->status), lunaText("Apply changes to use this address for scanning and games."));
      } else snprintf(status, sizeof(editor->status), lunaText("Enter a valid unicast IPv4 address, such as 192.168.1.10."));
    }
  } else if ((input & PAD_CROSS) && row == STORAGE_APPLY_ROW) {
    return storageApply(editor);
  } else if (((input & PAD_CROSS) && row == STORAGE_RESCAN_ROW) ||
             ((input & PAD_SQUARE) && source >= 0)) {
    if (storageHasChanges(settings)) {
      snprintf(status, sizeof(editor->status), lunaText("Apply changes before rescanning, or go Back to discard them."));
      return LUNA_CUBE_SUBMENU_STAY;
    }
    ModeType scan = row == STORAGE_RESCAN_ROW ? settings->enabled : storageSourceMode(source);
    if (!(scan & settings->enabled)) {
      snprintf(status, sizeof(editor->status), lunaText("Enable this source and apply changes before scanning it."));
      return LUNA_CUBE_SUBMENU_STAY;
    }
    if (!storageRequest(settings, scan)) return LUNA_CUBE_SUBMENU_DONE;
  }
  if (selected != editor->selected) editor->status[0] = 0;
  editor->selected = selected;
  return LUNA_CUBE_SUBMENU_STAY;
}

static const char *startMenuStatus(int hasLibrary) {
  int scanFailed = 0, scanIncomplete = 0;
  for (int source = 0; source < STORAGE_SOURCE_COUNT; source++) {
    if (STORAGE_STATUS[source].error) scanFailed = 1;
    if (STORAGE_STATUS[source].incomplete ||
        (STORAGE_STATUS[source].error && STORAGE_STATUS[source].games)) scanIncomplete = 1;
  }
  if (scanIncomplete) return lunaText("Some items could not be scanned");
  if (!hasLibrary) return lunaText(scanFailed ? "Scan failed" : "No games found");
  return NULL;
}

static void waitMenuButtonRelease(void) {
  while (pollInput() & (PAD_CROSS | PAD_CIRCLE | PAD_TRIANGLE | PAD_START))
    usleep(1000);
}

typedef struct {
  LunaCubePageFocus focus;
  int selected;
  const char *status;
  const char *path;
} IgrReturnEditor;

static void igrReturnSubmenuBegin(void *context) {
  IgrReturnEditor *editor = context;
  *editor = (IgrReturnEditor){.focus = {.selected = -1}};
  editor->path = lunaIgrReturnPath();
  if (*lunaIgrCustomPath() && editor->path != lunaIgrCustomPath())
    editor->status = "The configured return path is currently in use.";
}

static const char *igrReturnRowLabel(void *context, int row) {
  (void)context;
  return row ? "Use configured return path" : "Choose LUNA ELF";
}

static void igrReturnSubmenuDraw(void *context, float opacity) {
  IgrReturnEditor *editor = context;
  const LunaCubePage page = {.title = "PS2 IGR Return", .count = 2,
    .label = igrReturnRowLabel, .subtitle = *editor->path ? editor->path : lunaText("Default"),
    .status = editor->status, .libraryFooter = 1};
  uiCubeSubmenuPageDraw(&page, editor->selected, &editor->focus, opacity);
  PromptBar footer = PROMPT_TWO(ICON_CROSS, lunaText("Select"), ICON_CIRCLE, lunaText("Back"));
  uiCubeSubmenuFooterDraw(&footer, opacity);
}

static int igrReturnSubmenuInput(void *context, int input) {
  IgrReturnEditor *editor = context;
  if (input & (PAD_CIRCLE | PAD_TRIANGLE | PAD_START))
    return LUNA_CUBE_SUBMENU_BACK;
  if (input & PAD_UP) editor->selected = 0;
  else if (input & PAD_DOWN) editor->selected = 1;
  else if (input & PAD_CROSS) {
    char path[LUNA_IGR_PATH_SIZE] = "";
    if (!editor->selected) {
      const char *previousSection = browserPageSection;
      uiFileManagerSetPageSection("PS2 IGR Return");
      int chosen = pickElfFile(path, sizeof(path), "Choose LUNA ELF", lunaIgrDeviceSupported);
      uiFileManagerSetPageSection(previousSection);
      if (!chosen) return LUNA_CUBE_SUBMENU_STAY;
    }
    const char *error = lunaIgrSavePath(path);
    if (!error) editor->path = lunaIgrReturnPath();
    editor->status = error ? error : "Saved";
  }
  return LUNA_CUBE_SUBMENU_STAY;
}

static void uiAboutLunaLoop(void) {
  openLunaCredits();
  uint32_t last = uiNowMs(), elapsed = 0;
  int previous = pollInput(), paused = 0, finished = 0;
  for (;;) {
    const uint32_t now = uiNowMs();
    if (!paused && !finished) elapsed += now - last;
    last = now;
    const int held = pollInput(), pressed = held & ~previous;
    previous = held;
    if (pressed & (PAD_CIRCLE | PAD_TRIANGLE | PAD_START)) break;
    if (pressed & PAD_CROSS) {
      if (finished) { elapsed = 0; paused = 0; }
      else paused = !paused;
    }

    gsKit_clear(gsGlobal, GS_SETREG_RGBA(1, 3, 9, 128));
    gsKit_TexManager_nextFrame(gsGlobal);
    gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
    finished = drawLunaCredits(elapsed);
    const ButtonPrompt actions[] = {
        {ICON_CIRCLE, lunaText("Back")},
        {ICON_CROSS, lunaText(finished ? "Replay" : paused ? "Resume" : "Pause")}};
    const int center = gsGlobal->Width / 2;
    drawPromptBar(center-160, gsGlobal->Height-footerHeight+8, center+160,
                  gsGlobal->Height, 6, FooterTextColor, (PromptBar){NULL,actions,2});
    presentBrowserFrame();
  }
  closeLunaCredits();
  waitMenuButtonRelease();
}

static int uiSystemSettingsLoop(int hasLibrary, Target *target) {
  int selected = 0;
  StorageEditor storage = {0};
  VmcEditor vmc = {0};
  IgrReturnEditor igrReturn = {0};
  const LunaCubeSubmenu submenus[LUNA_SETTINGS_SUBMENU_COUNT] = {
    {.context=&vmc,.begin=vmcSubmenuBegin,.draw=vmcSubmenuDraw,
     .input=vmcSubmenuInput,.end=vmcCardArtRelease,.paneWidth=296},
    {.context=&storage,.begin=storageSubmenuBegin,.list=storageList,
     .input=storageSubmenuInput},
    uiDisplaySubmenu(),
    uiDefaultsSubmenu(target),
    {.context=&igrReturn,.begin=igrReturnSubmenuBegin,.draw=igrReturnSubmenuDraw,
     .input=igrReturnSubmenuInput}
  };
  for (;;) {
    int action = uiCubeSettingsLoop(&selected, startMenuStatus(hasLibrary), submenus);
    waitMenuButtonRelease();
    switch (action) {
      case LUNA_CUBE_BACK: return -1;
      case LUNA_CUBE_STORAGE:
        return STORAGE_UI_REFRESH;
      case LUNA_CUBE_DISPLAY:
        return LUNA_DISPLAY_UI_REFRESH;
      case LUNA_CUBE_ABOUT:
        uiAboutLunaLoop();
        break;
      case LUNA_CUBE_EXIT: return 1;
      case LUNA_CUBE_SHUTDOWN:
        // The cube menu requires a separate confirmation press before returning.
        powerOffConsole();
        while (1) sleep(1);
      default: return -1;
    }
  }
}

int uiMainMenuLoop(int hasLibrary, Target *target) {
  // Empty libraries still have a metadata device; no selected game is needed.
  Target settingsTarget = {0};
  if (!target) {
    for (int i=0;i<MAX_DEVICES;i++) {
      if (deviceModeMap[i].mountpoint && deviceModeMap[i].mode!=MODE_NONE &&
          deviceModeMap[i].mode!=MODE_ALL) {settingsTarget.device=&deviceModeMap[i];break;}
    }
    target=&settingsTarget;
  }
  LunaAppearance appearance;
  loadAppearance(target,&appearance);
  uiMenuAccentSet((LunaMenuAccent)appearance.menuAccent);
  if(!hasLibrary)setUIFont((UIFont)appearance.font);
  uiCubeMenuSetAppearance(&appearance.menuCubes);
  lunaAnimationApply(&appearance.animations,uiNowMs());
  lunaSpaceSetSpeed(appearance.spaceSpeed);
  lunaSpaceSetDepth(appearance.spaceDepth);
  setNeoAppearance(appearance.neoSpeed,appearance.neoDensity,appearance.neoColor);
  uiRingSetColor((LunaRingColor)appearance.ringColor);
  uiRingSetEffectsColor((LunaRingColor)appearance.ringEffectsColor);
  uiRingSetOrbInteriorColor((LunaRingColor)appearance.ringOrbInteriorColor);
  int showEntryBurst = 1;
  for (;;) {
    uiCubePanelGlassClose();
    int action = uiRingMenuLoop(hasLibrary, startMenuStatus(hasLibrary), showEntryBurst);
    // Consume the activation press before entering another interactive screen.
    waitMenuButtonRelease();
    if (action == LUNA_RING_LIBRARY) return 0;
    if (action == LUNA_RING_BROWSER) uiFileManagerLoop();
    else if (action == LUNA_RING_APPS) uiAppsLoop();
    else if (action == LUNA_MENU_APPEARANCE) uiAppearanceLoop(target);
    else {
      int result = uiSystemSettingsLoop(hasLibrary,target);
      if (result >= 0) return result;
    }
    showEntryBurst = 0;
  }
}
