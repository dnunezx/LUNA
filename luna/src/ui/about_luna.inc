// The rolling credits use the active font. The large author credit has its
// own native-size lettering so the opening can hold on a sharp, still frame.
#include "ui/language.h"
#include "ui/credits_name.h"

static LunaLogo creditName = {.width = CREDIT_NAME_WIDTH, .height = CREDIT_NAME_HEIGHT};

typedef struct {
  const char *text;
  enum { CREDIT_NAME, CREDIT_HEADING, CREDIT_THANKS } type;
} CreditLine;

static const CreditLine credits[] = {
    {"NHDDL", CREDIT_HEADING},
    {"Ivan V (pcm720)", CREDIT_NAME},
    {"Neutrino", CREDIT_HEADING},
    {"Rick Gaiser (Maximus32)", CREDIT_NAME},
    {"Open PS2 Loader", CREDIT_HEADING},
    {"Ifcaro   /   jimmikaelkael", CREDIT_NAME},
    {"Polo (polo35)   /   HD Project", CREDIT_NAME},
    {"volca   /   izdubar   /   hominem.te.esse", CREDIT_NAME},
    {"BatRastard   /   crazyc   /   dlanor", CREDIT_NAME},
    {"doctorxyz   /   reprep   /   belek666", CREDIT_NAME},
    {"Drivers and storage", CREDIT_HEADING},
    {"ps2dev   /   PS2SDK", CREDIT_NAME},
    {"Marcus R. Brown   /   SP193", CREDIT_NAME},
    {"MMCE   /   MMCEMAN", CREDIT_NAME},
    {"Warksmith   /   Wisi", CREDIT_NAME},
    {"ChaN   /   FatFs", CREDIT_NAME},
    {"Cheat engine", CREDIT_HEADING},
    {"Mathias Lafeldt (misfire)", CREDIT_NAME},
    {"Graphics and libraries", CREDIT_HEADING},
    {"gsKit   /   dmaKit", CREDIT_NAME},
    {"libpng   /   zlib   /   libtiff", CREDIT_NAME},
    {"Design and artwork", CREDIT_HEADING},
    {"PSBBN Definitive Project", CREDIT_NAME},
    {"NathanNeurotic (Ripto)", CREDIT_NAME},
    {"aap   /   Kenney", CREDIT_NAME},
    {"Special thanks", CREDIT_HEADING},
    {"GiGi", CREDIT_NAME},
    {"LUNA beta testers", CREDIT_THANKS},
    {"The PS2 homebrew community", CREDIT_THANKS},
};

static float creditFade(float t) {
  t = fminf(1, fmaxf(0, t));
  return t * t * (3 - 2 * t);
}

static float creditY(float y) {
  return y * gsGlobal->Height / 480.0f;
}

// Blue light at the vanishing point, with no seams at the edge of the glow.
static void creditHalo(float y, float rx, float ry, int alpha) {
  float cx = gsGlobal->Width * .5f, x0 = cx + rx, y0 = y;
  uint64_t center = GS_SETREG_RGBA(40, 107, 196, alpha);
  uint64_t edge = GS_SETREG_RGBA(40, 107, 196, 0);
  for (int i = 1; i <= 32; i++) {
    uint32_t phase = (uint32_t)i << 11;
    float x1 = cx + rx * discWave(phase + 0x4000) / 127;
    float y1 = y + ry * discWave(phase) / 127;
    gsKit_prim_triangle_gouraud(gsGlobal, cx, creditY(y), x0, creditY(y0),
                               x1, creditY(y1), 1, center, edge, edge);
    x0 = x1;
    y0 = y1;
  }
}

#include "about_space.inc"

void openLunaCredits(void) {
  uiCubeGenreBegin();
  prepareLunaLogoTexture(&creditName, creditNameCoverage, 0x00ffffff);
}

void closeLunaCredits(void) {
  // The crystal renderer drains the last frame's DMA before freeing its maps.
  uiCubeGenreEnd();
  releaseGraphicsTexture(&creditName.texture);
}

static void creditSky(float time) {
  creditHalo(84, 435, 340, 16);
  creditHalo(84, 240, 71, 13);
  // Fixed seeds keep the sky still on pause and identical on replay.
  uint32_t seed = 0x4c554e41;
  for (int i = 0; i < 190; i++) {
    seed = seed * 1664525u + 1013904223u;
    int x = 3 + (seed >> 16) % (gsGlobal->Width - 6);
    seed = seed * 1664525u + 1013904223u;
    int y = 3 + (seed >> 16) % (gsGlobal->Height - 6);
    int bright = (seed >> 10) & 3;
    int twinkle = discWave(seed + (uint32_t)(time * (3500 + bright * 800))) / 12;
    int alpha = 20 + 15 * bright + twinkle;
    if (i % 17 == 0) {
      uint64_t glow = GS_SETREG_RGBA(110, 177, 255, alpha / 3);
      gsKit_prim_sprite(gsGlobal, x-2, y, x+3, y+1, 1, glow);
      gsKit_prim_sprite(gsGlobal, x, y-2, x+1, y+3, 1, glow);
    }
    gsKit_prim_sprite(gsGlobal, x, y, x+1, y+1, 1, GS_SETREG_RGBA(199, 224, 255, alpha));
  }
}

// Native 710 x 109 wordmark geometry from luna-logo-white.png. Keep the
// strokes sharp at the wide opening size without enlarging the menu bitmap.
static void creditLogo(float y, float width, float opacity) {
  static const int bars[][4] = {
      {0,0,11,106}, {11,95,139,106}, {191,0,202,106}, {202,95,329,106},
      {318,0,329,59}, {381,0,520,11}, {381,47,393,106}, {509,11,520,106},
      {572,0,710,11}, {572,47,583,106}, {583,47,699,59}, {699,11,710,106}};
  if (opacity <= 0) return;
  float s = width / 710, left = (gsGlobal->Width - width) * .5f, top = y - s * 53;
  creditHalo(y, width * .8f, width * .27f, (int)(24 * opacity));
  creditHalo(y, width * .72f, width * .07f, (int)(18 * opacity));
  for (unsigned i = 0; i < sizeof(bars)/sizeof(bars[0]); i++) {
    float x1 = left + bars[i][0] * s, y1 = creditY(top + bars[i][1] * s);
    float x2 = left + bars[i][2] * s, y2 = creditY(top + bars[i][3] * s);
    gsKit_prim_sprite(gsGlobal, x1-1, y1-1, x2+1, y2+1, 2,
                      GS_SETREG_RGBA(107, 184, 255, (int)(32 * opacity)));
    gsKit_prim_sprite(gsGlobal, x1, y1, x2, y2, 2,
                      GS_SETREG_RGBA(216, 237, 255, (int)(128 * opacity)));
  }
}

// A row moves away along a tilted plane. Project each edge at its own
// depth so long lines narrow toward the top, including within a glyph.
// On the title cards the same lettering faces the viewer.
static void creditText(const char *text, float y, float size, int tilted,
                       float opacity, int accent) {
  if (opacity <= 0) return;
  const float center = gsGlobal->Width * .5f, width = getLineWidth(text);
  if (width <= 0) return;
  size = fminf(size, (gsGlobal->Width - 112) / width);
  const int alpha = (int)(128 * opacity);
  const uint64_t ink = accent ? GS_SETREG_RGBA(67, 107, 128, alpha)
                              : GS_SETREG_RGBA(119, 124, 128, alpha);
  float pen = -width * .5f;
  // Align held, native-size captions without snapping the moving crawl.
  const int native = !tilted && size == 1.0f;
  if (native) pen = roundf(pen);
  const float baseline = native ? roundf(creditY(y)) : creditY(y);
  while (*text) {
    const BMFontChar *g = getGlyph(lunaUTF8Next(&text));
    if (!g) continue;
    float left = (pen + g->xoffset) * size, right = left + g->width * size;
    float top = (g->yoffset - font->lineHeight * .5f) * size;
    float bottom = top + g->height * size;
    float a = 1 / (1 - top * tilted / 310), b = 1 / (1 - bottom * tilted / 310);
    float y1 = tilted ? creditY(42 + (y - 42) * a) : baseline + top;
    float y2 = tilted ? creditY(42 + (y - 42) * b) : baseline + bottom;
    float u = g->x, v = g->y, u2 = u + g->width, v2 = v + g->height;
    gsKit_prim_quad_texture(gsGlobal, fontPages[g->page],
        center+left*a, y1, u, v, center+right*a, y1, u2, v,
        center+left*b, y2, u, v2, center+right*b, y2, u2, v2, 3, ink);
    pen += g->xadvance;
  }
}

static void creditAuthor(float y, float scale, float opacity) {
  if (opacity <= 0) return;
  GSTEXTURE *texture = &creditName.texture;
  texture->Filter = scale == 1.0f ? GS_FILTER_NEAREST : GS_FILTER_LINEAR;
  if (!bindTextureSafe(gsGlobal, texture)) {
    creditText("Danny Nunez", y, 1.85f * scale, 0, opacity, 0);
    return;
  }
  float width = CREDIT_NAME_WIDTH * scale, height = CREDIT_NAME_HEIGHT * scale;
  float left = (gsGlobal->Width - width) * .5f, top = creditY(y) - height * .5f;
  if (scale == 1.0f) {
    left = roundf(left);
    top = roundf(top);
  }
  gsKit_prim_sprite_texture(gsGlobal, texture, left, top, 1, 1,
      left + width, top + height, 1 + CREDIT_NAME_WIDTH, 1 + CREDIT_NAME_HEIGHT,
      3, GS_SETREG_RGBA(119, 124, 128, (int)(128 * opacity)));
}

int drawLunaCredits(uint32_t elapsedMs) {
  const float time = elapsedMs * .001f;
  const uint64_t blend = gsGlobal->PrimAlpha;
  const int alpha = gsGlobal->PrimAlphaEnable, pabe = gsGlobal->PABE;
  const int alphaTest = gsGlobal->Test->ATE, layout = setAuthoredTextLayout(0);
  int filters[font->pageCount];
  for (int i = 0; i < font->pageCount; i++) {
    filters[i] = fontPages[i]->Filter;
    fontPages[i]->Filter = GS_FILTER_LINEAR;
  }
  gsKit_set_test(gsGlobal, GS_ATEST_OFF);
  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
  creditSky(time);
  creditJourney(time);

  if (time < 10) {
    float retreat = creditFade((time - 2) / 7);
    float logo = creditFade(time / 1.1f) * (1 - creditFade((time - 6) / 3));
    creditLogo(214 - 132 * retreat, 368 - 288 * retreat, logo);
    float byline = creditFade((time - 3.2f) / 1.2f) * (1 - creditFade((time - 7) / 2.6f));
    float q = 1 - .63f * creditFade((time - 6.4f) / 4);
    creditText(lunaText("by"), 80 + 164*q, q, 0, byline, 1);
    creditAuthor(80 + 205*q, q, byline);
    creditText("dnunezx   /   2026", 80 + 246*q, q, 0, byline, 1);
#ifdef GIT_VERSION
    creditText("LUNA   /   " GIT_VERSION, 80 + 286*q, .9f*q, 0, logo, 1);
#endif
  }

  float distance = (time - 7.6f) * 26;
  for (unsigned i = 0; i < sizeof(credits)/sizeof(credits[0]); i++) {
    const CreditLine *line = &credits[i];
    int heading = line->type == CREDIT_HEADING;
    if (i) distance -= heading ? 64 : 40;
    if (distance <= 0 || distance >= 850) continue;
    float q = 310 / (310 + distance);
    float y = 42 + 374*q;
    float opacity = creditFade((416 - y) / 50) * creditFade((y - 165) / 85);
    const char *text = line->type == CREDIT_NAME ? line->text : lunaText(line->text);
    creditText(text, y, (heading ? 1.8f : 1.55f)*q, 1, opacity, heading);
  }
  float end = creditFade((distance - 620) / 90);
  if (end > 0) {
    creditLogo(177, 230, end);
    creditText("LIMEN UMBRAE NEXUS ARCANUM", 225, .88f, 0, end, 1);
    creditText("github.com/dnunezx/LUNA", 283, 1.1f, 0, end, 0);
#ifdef GIT_VERSION
    creditText("LUNA   /   " GIT_VERSION, 317, .9f, 0, end, 1);
#endif
  }
  for (int i = 0; i < font->pageCount; i++) fontPages[i]->Filter = filters[i];
  setAuthoredTextLayout(layout);
  gsGlobal->PrimAlphaEnable = alpha;
  gsKit_set_primalpha(gsGlobal, blend, pabe);
  gsKit_set_test(gsGlobal, alphaTest ? GS_ATEST_ON : GS_ATEST_OFF);
  return end >= 1;
}
