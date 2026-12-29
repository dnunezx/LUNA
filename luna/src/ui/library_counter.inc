// The resident 256x256 font pages have a blank band between their last
// alphabet row (ends at 194) and the Nexus space glyph at 252. Populate it
// once on a font change. No per-frame uploads or allocations are needed.
enum { COUNTER_U = 4, COUNTER_V = 202, COUNTER_CELL = 20 };

static const NexusGlyph *counterGlyphs(LibraryCounter kind) {
  return activeUIFont == UI_FONT_PSBBN ? nexusCounterGlyphs[kind] : dejavuCounterGlyphs[kind];
}

static void prepareCounterGlyphs(GSTEXTURE *page) {
  const int nexus = activeUIFont == UI_FONT_PSBBN;
  const uint8_t *masks = nexus ? nexusCounterMasks : dejavuCounterMasks;
  u32 *pixels = page->Mem;
  for (int row = COUNTER_GAME; row <= COUNTER_PAGE; row++) {
    const NexusGlyph *glyphs = counterGlyphs(row);
    for (int i = 0; i < 11; i++) {
      const NexusGlyph *g = &glyphs[i];
      const uint8_t *src = masks + g->offset;
      int u = COUNTER_U + i * COUNTER_CELL, v = COUNTER_V + row * COUNTER_CELL;
      // Include transparent gutters for fractional sampling. Nexus uses
      // the same vertical coverage filter as its native menu labels.
      for (int y = -2; y < g->h + 2; y++) {
        for (int x = -1; x <= g->w; x++) {
          int coverage = 0;
          if (x >= 0 && x < g->w) {
            if (y >= 0 && y < g->h) coverage = src[y * g->w + x];
            if (nexus) {
              coverage -= 2 * (coverage / 4);
              if (y > 0 && y <= g->h) coverage += src[(y - 1) * g->w + x] / 4;
              if (y >= -1 && y + 1 < g->h) coverage += src[(y + 1) * g->w + x] / 4;
            }
          }
          pixels[(v + y) * page->Width + u + x] = 0xffffffU | ((u32)(coverage >> 1) << 24);
        }
      }
    }
  }
}

static int counterIndex(char c) {
  return c >= '0' && c <= '9' ? c - '0' : c == '/' ? 10 : 11;
}

static void counterPass(const NexusGlyph *glyphs, const char *text, int pen, float anchor, float sx,
                        float baseline, float sy, int v, int z, uint64_t color) {
  for (const char *p = text; *p; p++) {
    int i = counterIndex(*p);
    const NexusGlyph *g = &glyphs[i];
    if (g->w) {
      // Preserve the 26.6 advances. Put the fractional part into the UV
      // so the GS blends adjacent samples instead of rounding each digit.
      int pos = pen + g->left * 64 + (p != text && activeUIFont == UI_FONT_PSBBN ? 32 : 0);
      float x = anchor + ((pos >> 6) - anchor) * sx;
      float u = COUNTER_U + i * COUNTER_CELL - (pos & 63) / 64.f;
      float y = baseline - (g->top + 1) * sy;
      gsKit_prim_sprite_texture(gsGlobal, fontPages[0], x, y, u, v - 1,
          x + (g->w + 1) * sx, y + (g->h + 2) * sy, u + g->w + 1, v + g->h + 1, z, color);
    }
    pen += g->advance + 64;
  }
}

static void drawCounter(int left, int top, int right, int z, LibraryCounter kind,
                        uint8_t alignment, float opacity, const char *text, int shadow) {
  if (opacity <= 0 || !*text || right <= left) return;
  const NexusGlyph *glyphs = counterGlyphs(kind);
  int width = 0;
  for (const char *p = text; *p; p++) width += glyphs[counterIndex(*p)].advance + 64;
  int centered = alignment & ALIGN_HCENTER;
  int anchor = centered ? (left + right) * 32 : right * 64;
  int pen = anchor - (centered ? width / 2 : width);
  // Only compress runs that outgrow the assigned span. DejaVu extends a
  // pixel to the left of its pen. The optional shadow uses the same pitch.
  int extent = (width + 63) / 64 + (activeUIFont == UI_FONT_DEJAVU ? 1 : 0);
  float sx = extent > right - left ? (right - left) / (float)extent : 1.f;
  // Keep the view's existing screen-space anchor and original line box.
  const float sy = gsGlobal->Height / 480.f;
  float offset = activeUIFont == UI_FONT_PSBBN
      ? (nexusCounterAscender[kind] + nexusCounterDescender[kind]) / 128.f
      : (kind == COUNTER_GAME ? 4.f : 5.f);
  float baseline = top + getFontLineHeight() * .5f + offset * sy;
  int v = COUNTER_V + kind * COUNTER_CELL;
  int alpha = opacity >= 1 ? 128 : (int)(128 * opacity);
  GSTEST test = *gsGlobal->Test;
  uint64_t blend = gsGlobal->PrimAlpha;
  int enabled = gsGlobal->PrimAlphaEnable, pabe = gsGlobal->PABE;
  int filter = fontPages[0]->Filter;
  fontPages[0]->Filter = GS_FILTER_LINEAR;
  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
  beginFontDraw();
  if (shadow)
    counterPass(glyphs, text, pen + 2 * 64, anchor / 64.f + 2, sx, baseline + 2 * sy, sy, v, z,
                GS_SETREG_RGBA(0, 0, 0, alpha * 95 / 255));
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 2, 0, 1, 128), 0);
  counterPass(glyphs, text, pen, anchor / 64.f, sx, baseline, sy, v, z, GS_SETREG_RGBA(100, 100, 100, alpha));
  fontPages[0]->Filter = filter;
  gsKit_set_primalpha(gsGlobal, blend, pabe);
  gsGlobal->PrimAlphaEnable = enabled;
  *gsGlobal->Test = test;
  gsKit_set_test(gsGlobal, test.ATE ? GS_ATEST_ON : GS_ATEST_OFF);
}

void drawLibraryCounter(int left, int top, int right, int z, LibraryCounter kind,
                        uint8_t alignment, float opacity, const char *text) {
  drawCounter(left, top, right, z, kind, alignment, opacity, text, 1);
}

void drawUnshadowedLibraryCounter(int left, int top, int right, int z, LibraryCounter kind,
                                  uint8_t alignment, float opacity, const char *text) {
  drawCounter(left, top, right, z, kind, alignment, opacity, text, 0);
}
