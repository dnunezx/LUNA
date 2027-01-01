static int vmcDiscFilename(const char *path) {
  const char *ext=strrchr(path,'.');
  return ext && (!strcasecmp(ext,".vcd") || !strcasecmp(ext,".cue"));
}
// These pickers present a frame before reading the shared browser controls.
// Leave non-navigation commands to the owner, including confirmation defaults.
static int vmcListInput(BrowserSelector *selector,int *selected,int count) {
  int input=fileMenuInput(selector);
  if(input&(PAD_CIRCLE|PAD_TRIANGLE))return input;
  if(!(input&(PAD_UP|PAD_DOWN)))return input;
  *selected=fileMenuMove(*selected,count,input&PAD_UP?-1:1);
  return 0;
}

static int vmcFindEntry(const BrowserEntry *entries,int count,const char *name,int offset) {
  for(int i=0;i<count;i++)if(!strcmp(entries[i].name,name))return i+offset;
  return 0;
}

// These synchronous folder pickers use loadDirectory instead of BrowserPane.
// Keep the parent window while the child name is restored after a rescan.
typedef struct { int first[BROWSER_HISTORY_MAX],depth; } VmcFolderHistory;
static void vmcFolderStep(VmcFolderHistory *history,BrowserSelector *list,int entering) {
  int first=0;
  if(entering) {
    if(history->depth<BROWSER_HISTORY_MAX)
      history->first[history->depth]=list->first;
    history->depth++;
  } else if(history->depth && --history->depth<BROWSER_HISTORY_MAX)
    first=history->first[history->depth];
  *list=(BrowserSelector){.selected=-1,.first=first};
  fileMenuResume(list);
}

static int ps1ActionRow(int index, char *name, size_t nameSize, char *detail,
    size_t detailSize, void *context) {
  const char *const *labels = context;
  snprintf(name, nameSize, "%s", lunaText(labels[index])); detail[0] = 0;
  (void)detailSize; return 1;
}
static int vmcActions(const char *title, const char *subtitle, const char *status,
    const char *const *labels, int count, int selected, BrowserSelector *selector) {
  fileMenuResume(selector);
  for (;;) {
    drawBrowserFrameSelected(lunaText(title), subtitle, lunaText(status),
        PROMPT_TWO(ICON_CROSS, lunaText("Select"), ICON_TRIANGLE, lunaText("Back")),
        count, selected, ps1ActionRow, (void *)labels, selector);
    int input = vmcListInput(selector,&selected,count);
    if (input & (PAD_CIRCLE | PAD_TRIANGLE)) return -1;
    if (input & PAD_CROSS) return selected;
  }
}
static int ps1Action(const char *title, const char *subtitle, const char *status,
    const char *const *labels, int count, int selected) {
  BrowserSelector selector = {.selected = -1};
  return vmcActions(title,subtitle,status,labels,count,selected,&selector);
}
static void ps1Message(const char *message) {
  static const char *const back[] = {"Back"};
  ps1Action("Virtual Memory Cards", "", message, back, 1, 0);
}
static int ps1Confirm(const char *title, const char *detail) {
  static const char *const actions[] = {"Cancel", "Continue"};
  return ps1Action(title, "Virtual Memory Cards", detail, actions, 2, 0) == 1;
}
static void ps1StatusFrame(const char *message, PromptBar footer) {
  if(browserPageSection) {
    LunaCubePageFocus focus={.selected=-1};
    LunaCubePage page={.title="Virtual Memory Cards",.sectionTitle=browserPageSection,.browserLayout=1,
        .count=-1,.status=message,.libraryFooter=1};
    uiCubeHubPageDraw(&page,0,&focus);
    drawBrowserPageFooter(footer);
    presentBrowserFrame();
    return;
  }
  int left = keepoutArea + 30, right = gsGlobal->Width - left;
  gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
  drawBrowserSheet(0);
  fileMenuHeading(left,headerHeight-getFontLineHeight(),right,lunaText("Virtual Memory Cards"));
  drawTextWindow(left + 18, headerHeight + 40, right - 18,
      gsGlobal->Height - footerHeight, 0, HeaderTextColor, ALIGN_LEFT, lunaText(message));
  drawPromptBar(left + 18, gsGlobal->Height - footerHeight, right,
      gsGlobal->Height, 0, FooterButtonColor, footer);
  presentBrowserFrame();
}
static void ps1Busy(const char *message) {
  ps1StatusFrame(message, PROMPT_TEXT(lunaText("Please wait until the operation finishes.")));
}

// Single-card backups may be longer than the game or disc path they came from.
static int vmcPickPath(int folder, const char *heading, char *out, size_t capacity) {
  BrowserRoot *roots = calloc(BROWSER_MAX_ROOTS, sizeof(*roots));
  BrowserEntry *entries = calloc(BROWSER_MAX_ENTRIES, sizeof(*entries));
  if (!roots || !entries) { free(roots); free(entries); return 0; }
  int rootCount = collectRoots(roots), active = -1, selected = 0, count = 0, truncated = 0, result = 0;
  char path[LUNA_VMC_PATH] = "";
  int loaded = 1;
  const char *status = NULL;
  BrowserSelector selector = {.selected = -1};
  VmcFolderHistory history={0};
  fileMenuResume(&selector);
  for (;;) {
    drawBrowserFrameSelected(lunaText(heading), active < 0 ? lunaText("Choose a drive") : path,
        !loaded ? lunaText("Cannot read this folder. Go back and try again.") :
        status ? status : truncated ? lunaText("Only the first 512 entries are shown.") :
        folder==1 ? lunaText("Square chooses this folder. Cross opens a folder.") :
        folder==2 ? lunaText("Choose a CUE or VCD on the game's drive.") : lunaText("Choose a raw memory card image."),
        !loaded ? PROMPT_ONE(ICON_TRIANGLE, lunaText("Back")) :
        folder==1 && active >= 0 ? PROMPT_TWO(ICON_SQUARE, lunaText("Choose folder"), ICON_TRIANGLE, lunaText("Back")) :
        PROMPT_TWO(ICON_CROSS, lunaText("Open/Select"), ICON_TRIANGLE, lunaText("Back")),
        active < 0 ? rootCount : count, selected,
        active < 0 ? rootRow : fileRow, active < 0 ? (void *)roots : (void *)entries, &selector);
    int total = active < 0 ? rootCount : count;
    int input = vmcListInput(&selector,&selected,total);
    if (input & (PAD_CIRCLE | PAD_TRIANGLE)) {
      if (active < 0) break;
      const char *root = roots[active].path;
      char *slash = strrchr(path, '/');
      if (!slash || !strcmp(path, root)) {
        clearEntries(entries, count); count = 0; selected = active; active = -1;
        loaded = 1; truncated = 0;
      } else {
        // Keep the mount's original trailing slash and never walk above it.
        int atRoot = (size_t)(slash - path) <= strlen(root);
        *slash = 0;
        loaded = loadDirectory(atRoot ? root : path, entries, &count, &truncated);
        selected = vmcFindEntry(entries,count,slash+1,0);
        if (atRoot) strcpy(path, root);
      }
      vmcFolderStep(&history,&selector,0); status = NULL; continue;
    }
    if (!loaded) continue;
    if (folder==1 && active >= 0 && (input & PAD_SQUARE)) {
      if (strlen(path) >= capacity) status = lunaText("The current path is too long.");
      else { strcpy(out, path); result = 1; break; }
    } else if (total && (input & PAD_CROSS)) {
      if (active < 0) {
        if (strlen(roots[selected].path) >= sizeof(path)) {
          status = lunaText("The current path is too long."); continue;
        }
        active = selected;
        strcpy(path, roots[active].path);
      } else {
        char child[LUNA_VMC_PATH];
        if (!joinPath(child, sizeof(child), path, entries[selected].name)) {
          status = lunaText("The current path is too long."); continue;
        }
        if (!entries[selected].isDirectory) {
          if (folder==1 || (folder==2 && !vmcDiscFilename(child))) continue;
          if (strlen(child) >= capacity) { status = lunaText("The current path is too long."); continue; }
          strcpy(out, child); result = 1; break;
        }
        strcpy(path, child);
      }
      loaded = loadDirectory(path, entries, &count, &truncated); selected = 0;
      vmcFolderStep(&history,&selector,1);
      status = NULL;
    }
  }
  clearEntries(entries, count); free(entries); free(roots); return result;
}

// PS1 disc sets, paired cards and the export folder retain their existing limit.
static int ps1PickPath(int folder, const char *heading, char out[256]) {
  return vmcPickPath(folder, heading, out, 256);
}

typedef int (*VmcAssignCard)(const char *path, void *context);
static int vmcCardMenu(int platform,const char *path,VmcAssignCard assign,void *context);
static int vmcBrowse(int platform,const char *root,VmcAssignCard assign,void *context);
