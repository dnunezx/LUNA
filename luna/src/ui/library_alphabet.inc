// The active library view already contains the platform and Favorites filters.
enum { ALPHABET_COLUMNS = 7, ALPHABET_ROWS = 4, ALPHABET_SIZE = 27 };
typedef struct {
  int first[ALPHABET_SIZE], count[ALPHABET_SIZE];
  int selected, open, waitRelease, held;
  uint32_t repeatAt;
  LunaMenuFocus focus;
  int repeated;
} LibraryAlphabet;

static int alphabetBucket(const char *name) {
  // Match compareTargetNames' ASCII casing without changing library order.
  unsigned char c = (unsigned char)name[0];
  if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
  return c >= 'A' && c <= 'Z' ? 1 + c - 'A' : 0;
}

static void alphabetOpen(LibraryAlphabet *picker, TargetList *titles, int selected) {
  *picker = (LibraryAlphabet){.open = 1};
  for (int i = 0; i < titles->total; i++) {
    int bucket = alphabetBucket(getTargetByIdx(titles, i)->name);
    if (!picker->count[bucket]) picker->first[bucket] = i;
    picker->count[bucket]++;
    if (i == selected) picker->selected = bucket;
  }
}

static int alphabetStep(const LibraryAlphabet *picker, int direction, int stride) {
  int start = picker->selected;
  for (int i = 0; i < ALPHABET_SIZE; i++) {
    int next = lunaNavWrap(ALPHABET_SIZE, start + direction * (stride + i));
    if (next != start && picker->count[next]) return next;
  }
  return start;
}

// Center the last six letters. Measure horizontal distances in half cells.
static int alphabetColumn(int index) {
  return 2 * (index % ALPHABET_COLUMNS) + (index / ALPHABET_COLUMNS == ALPHABET_ROWS - 1);
}

static int alphabetVertical(const LibraryAlphabet *picker, int direction) {
  int column = alphabetColumn(picker->selected);
  int row = picker->selected / ALPHABET_COLUMNS;
  for (int i = 1; i < ALPHABET_ROWS; i++) {
    int first = lunaNavWrap(ALPHABET_ROWS, row + direction * i) * ALPHABET_COLUMNS;
    int best = -1, distance = ALPHABET_COLUMNS * 2;
    for (int j = first; j < first + ALPHABET_COLUMNS && j < ALPHABET_SIZE; j++) {
      if (!picker->count[j]) continue;
      int delta = alphabetColumn(j) - column;
      if (delta < 0) delta = -delta;
      // Prefer the same logical column when two centered cells are equidistant.
      if (delta < distance || (delta == distance &&
          j % ALPHABET_COLUMNS == picker->selected % ALPHABET_COLUMNS)) {
        distance = delta;
        best = j;
      }
    }
    if (best >= 0) return best;
  }
  return picker->selected;
}

// Only a confirmed selection returns a library index. Suppress the closing
// press until neutral so Cross cannot launch and Circle cannot switch views.
static int alphabetInput(LibraryAlphabet *picker, int input, int pressed, uint32_t now) {
  if (pressed & (PAD_CIRCLE | PAD_L2 | PAD_CROSS)) {
    picker->open = 0;
    picker->waitRelease = 1;
    return pressed & (PAD_CIRCLE | PAD_L2) ? -1 : picker->first[picker->selected];
  }
  int move = input & (PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN | PAD_L1 | PAD_R1);
  picker->repeated=0;
  if (move != picker->held) {
    picker->held = move;
    picker->repeatAt = now + 320;
    if (!(move & pressed)) return -1;
  } else if (!move || (int32_t)(now - picker->repeatAt) < 0) {
    return -1;
  } else {
    picker->repeatAt = now + 105;
    picker->repeated=1;
  }
  if (move & (PAD_L1 | PAD_R1))
    picker->selected = alphabetStep(picker, move & PAD_L1 ? -1 : 1, 5);
  else if (move & (PAD_UP | PAD_DOWN))
    picker->selected = alphabetVertical(picker, move & PAD_UP ? -1 : 1);
  else
    picker->selected = alphabetStep(picker, move & PAD_LEFT ? -1 : 1, 1);
  return -1;
}

static int alphabetY(int y) {
  return (y * gsGlobal->Height + 240) / 480;
}

// Keep the soft edge of the dim library backdrop.
static void alphabetGlow(int x, int y, int rx, int ry, uint64_t color) {
  const uint64_t clear = color & ~(0xffULL << 24);
  float lastX = x + rx, lastY = y;
  for (int i = 1; i <= 16; i++) {
    const uint32_t phase = (uint32_t)i << 12;
    const float nextX = x + discWave(phase + 0x4000) * rx / 127.0f;
    const float nextY = y + discWave(phase) * ry / 127.0f;
    gsKit_prim_triangle_gouraud(gsGlobal, x, y, lastX, lastY, nextX, nextY,
                                1, color, clear, clear);
    lastX = nextX;
    lastY = nextY;
  }
}

static void drawAlphabetMatch(const char *name, int matches) {
  char count[56];
  snprintf(count, sizeof(count), lunaText(matches == 1 ? "%d game" : "%d games"), matches);
  const int countWidth=uiMenuInkWidth(count,158),gap=24;
  const int width=uiMenuInkWidth(name,396-gap-countWidth);
  const int x=(gsGlobal->Width-width-gap-countWidth)/2;
  const int y=alphabetY(332),dot=x+width+gap/2,top=y-getFontLineHeight()/2;
  uiMenuInkDraw(x,top,x+width,7,name,0,LUNA_INK_LABEL,1);
  gsKit_prim_sprite(gsGlobal,dot-1,y-1,dot+2,y+2,5,HeaderTextColor);
  uiMenuInkDraw(x+width+gap,top,gsGlobal->Width-x,7,count,0,LUNA_INK_HEADING,1);
}

static void drawLibraryAlphabet(LibraryAlphabet *picker, TargetList *titles) {
  const int center = gsGlobal->Width / 2;
  const uint64_t blend = gsGlobal->PrimAlpha;
  const int alpha = gsGlobal->PrimAlphaEnable, pabe = gsGlobal->PABE;
  const int alphaTest = gsGlobal->Test->ATE;
  gsKit_set_test(gsGlobal, GS_ZTEST_OFF);
  gsKit_set_test(gsGlobal, GS_ATEST_OFF);
  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);

  // Leave a trace of the library around the edges, quieting artwork under the letters.
  gsKit_prim_sprite(gsGlobal, 0, 0, gsGlobal->Width, gsGlobal->Height, 0,
                    GS_SETREG_RGBA(0, 0, 0, 116));
  alphabetGlow(center, alphabetY(215), 410, alphabetY(286), GS_SETREG_RGBA(0, 0, 0, 108));

  const int selected=picker->selected,line=getFontLineHeight();
  static const char letters[]="#ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  char active[]={letters[selected],0};
  int cx=center+(alphabetColumn(selected)-6)*25;
  int cy=alphabetY(147+selected/ALPHABET_COLUMNS*44);
  int width=uiMenuInkWidth(active,48);
  uiMenuRowFocusRepeat(&picker->focus,selected,picker->repeated,cx-width/2,cy-line/2,width,line,1);
  for(int i=0;i<ALPHABET_SIZE;i++) {
    char letter[]={letters[i],0};
    int x=center+(alphabetColumn(i)-6)*25,y=alphabetY(147+i/ALPHABET_COLUMNS*44);
    int w=uiMenuInkWidth(letter,48);
    uiMenuInkDraw(x-w/2,y-line/2,x+24,7,letter,0,
                  picker->count[i]?LUNA_INK_LABEL:LUNA_INK_DISABLED,1);
  }

  const ButtonPrompt header = {ICON_L2, "A - Z"};
  drawPromptBar(center-85, alphabetY(76), center+85, alphabetY(116), 6, ColorGrey,
                (PromptBar){NULL,&header,1});
  Target *first = getTargetByIdx(titles, picker->first[selected]);
  drawAlphabetMatch(first->name, picker->count[selected]);
  const ButtonPrompt actions[] = {{ICON_CROSS,lunaText("Jump")}, {ICON_CIRCLE,lunaText("Cancel")}};
  drawPromptBar(center-150, alphabetY(360), center+150, alphabetY(400), 6, FooterTextColor,
                (PromptBar){NULL,actions,2});
  gsGlobal->PrimAlphaEnable = alpha;
  gsKit_set_primalpha(gsGlobal, blend, pabe);
  gsKit_set_test(gsGlobal, alphaTest ? GS_ATEST_ON : GS_ATEST_OFF);
  gsKit_set_test(gsGlobal, GS_ZTEST_ON);
}
