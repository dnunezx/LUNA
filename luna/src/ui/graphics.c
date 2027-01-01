#include "ui/animation.h"
// LUNA 2026
#include "ui/graphics.h"
#include "ui/ui.h"
#include "ui/dejavu_sans.h"
#include "ui/psbbn_nexus_font.h"
#include "ui/nexus_counter_glyphs.h"
#include "ui/dejavu_counter_glyphs.h"
#include "ui/menu_focus.h"
#include "ui/menu_accent.h"
#include "ui/menu_text.h"
#include "ui/utf8.h"
#include "ui/navigation.h"
#include "ui/icons.h"
#include "ui/luna_wordmark.h"
#include "ui/view_internal.h"
#include "ui/underground.h"
#include <dmaKit.h>
#include <errno.h>
#include <fcntl.h>
#include <gsKit.h>
#include <gsToolkit.h>
#include <kernel.h>
#include <malloc.h>
#include <math.h>
#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Fonts and icons use coverage for fades. Artwork uses inverse GS alpha.
typedef enum { PNG_GS_COVERAGE, PNG_GS_INVERSE } PngAlphaMode;
static int decodePngMemory(GSTEXTURE *texture, const void *buf, size_t size, PngAlphaMode mode);

// Array of initialized GS textures containing font pages
GSTEXTURE **fontPages;
// Graphics textures
GSTEXTURE *icons;
typedef struct {
  GSTEXTURE texture;
  int width, height;
} LunaLogo;
static LunaLogo headerLogo = {.width=LUNA_WORDMARK_WIDTH, .height=LUNA_WORDMARK_HEIGHT};
enum { THEMED_LOGO_WIDTH=78 };
static const u32 headerSilver = 205u | (210u << 8) | (221u << 16);

// Keep only the selected font's texture decoded and resident.
static const BMFont *font = &BMFONT_DEJAVU_SANS;
// All UI text uses 3.1.3 glyph bounds. The Start ring retains its authored
// kerning and palette treatment around the frame, including prompts.
static int authoredTextLayout;
// Quick-menu labels have already received their palette color.
static int quickMenuTextColor;

int setAuthoredTextLayout(int enabled) {
  const int previous = authoredTextLayout;
  authoredTextLayout = enabled != 0;
  return previous;
}
static UIFont activeUIFont = UI_FONT_DEJAVU;
static u32 fontVram = GSKIT_ALLOC_ERROR;
static u32 fontVramSize;
static int graphicsInitialized;

static void finishGraphicsTransfers(void) {
  if (gsGlobal == NULL)
    return;
  // Inline uploads keep their source pixels until the queued DMA completes.
  gsKit_queue_exec(gsGlobal);
  gsKit_finish();
  dmaKit_wait_fast();
}

static void releaseGraphicsTexture(GSTEXTURE *texture) {
  if (texture == NULL)
    return;
  if (gsGlobal != NULL && texture->Vram != 0)
    gsKit_TexManager_free(gsGlobal, texture);
  free(texture->Mem);
  free(texture->Clut);
  memset(texture, 0, sizeof(*texture));
}

int reserveUIFontVRAM(void) {
  if (gsGlobal == NULL)
    return -1;
  if (fontVramSize != 0)
    return 0;
  const BMFont *const fonts[] = {&BMFONT_DEJAVU_SANS, &BMFONT_PSBBN_NEXUS};
  u32 largest = 0;

  for (int i = 0; i < UI_FONT_COUNT; i++) {
    const u32 bytes = gsKit_texture_size(fonts[i]->scaleW, fonts[i]->scaleH,
                                          GS_PSM_CT32) * fonts[i]->pageCount;
    if (bytes > largest)
      largest = bytes;
  }
  u32 address = gsKit_vram_alloc(gsGlobal, largest, GSKIT_ALLOC_USERBUFFER);
  if (address == GSKIT_ALLOC_ERROR)
    return -1;
  fontVram = address;
  fontVramSize = largest;
  return 0;
}

static void releaseFontPages(void) {
  if (fontPages == NULL)
    return;
  for (int i = 0; i < font->pageCount; i++) {
    if (fontPages[i] == NULL)
      continue;
    free(fontPages[i]->Mem);
    free(fontPages[i]->Clut);
    free(fontPages[i]);
  }
  free(fontPages);
  fontPages = NULL;
}

static void releaseGraphicsResources(void) {
  finishGraphicsTransfers();
  uiMenuFocusClose();
  uiMenuTextClose();
  // Font pages use the reserved user buffer, not texture-manager allocations.
  releaseFontPages();
  releaseGraphicsTexture(icons);
  free(icons);
  icons = NULL;
  releaseGraphicsTexture(&headerLogo.texture);
  graphicsInitialized = 0;
}

static void prepareLunaLogoTexture(LunaLogo *logo, const unsigned char *coverage, u32 rgb) {
  // Leave a transparent border around each native-size wordmark.
  GSTEXTURE *texture = &logo->texture;
  texture->Width = 1;
  texture->Height = 1;
  while (texture->Width < logo->width + 2) texture->Width *= 2;
  while (texture->Height < logo->height + 2) texture->Height *= 2;
  texture->PSM = GS_PSM_CT32;
  texture->Filter = GS_FILTER_NEAREST;
  const int count = texture->Width * texture->Height;
  texture->Mem = memalign(128, count * sizeof(u32));
  if (texture->Mem == NULL)
    return;
  u32 *pixels = texture->Mem;
  for (int i = 0; i < count; i++)
    pixels[i] = rgb;
  for (int y = 0; y < logo->height; y++)
    for (int x = 0; x < logo->width; x++) {
      const u32 alpha = coverage[y * logo->width + x] * 128U / 255U;
      pixels[(y + 1) * texture->Width + x + 1] = rgb | (alpha << 24);
    }
}

static void prepareCounterGlyphs(GSTEXTURE *page);

int setUIFont(UIFont selection) {
  if (selection < UI_FONT_DEJAVU || selection >= UI_FONT_COUNT)
    return -1;
  if (gsGlobal == NULL || fontVram == GSKIT_ALLOC_ERROR || fontVramSize == 0)
    return -1;
  if (selection == activeUIFont && fontPages != NULL)
    return 0;
  const BMFont *next = selection == UI_FONT_PSBBN ?
                           &BMFONT_PSBBN_NEXUS : &BMFONT_DEJAVU_SANS;
  const u32 pageSize = gsKit_texture_size(next->scaleW, next->scaleH,
                                           GS_PSM_CT32);
  if (pageSize * next->pageCount > fontVramSize)
    return -1;
  GSTEXTURE **nextPages = calloc(next->pageCount, sizeof(*nextPages));
  if (nextPages == NULL)
    return -1;
  for (int i = 0; i < next->pageCount; i++) {
    nextPages[i] = calloc(1, sizeof(*nextPages[i]));
    if (nextPages[i] == NULL ||
        decodePngMemory(nextPages[i], next->pages[i].data, next->pages[i].size,
                        PNG_GS_COVERAGE)) {
      for (int j = 0; j <= i; j++) {
        if (nextPages[j] != NULL) {
          free(nextPages[j]->Mem);
          free(nextPages[j]->Clut);
          free(nextPages[j]);
        }
      }
      free(nextPages);
      return -1;
    }
  }
  finishGraphicsTransfers();
  releaseFontPages();
  font = next;
  fontPages = nextPages;
  activeUIFont = selection;
  for (int i = 0; i < next->pageCount; i++) {
    GSTEXTURE *page = fontPages[i];
    if (i == 0) prepareCounterGlyphs(page);
    page->Vram = fontVram + pageSize * i;
    gsKit_setup_tbw(page);
    SyncDCache(page->Mem, (u8 *)page->Mem + pageSize);
    gsKit_texture_send_inline(gsGlobal, page->Mem, page->Width, page->Height,
                              page->Vram, page->PSM, page->TBW, GS_CLUT_NONE);
  }
  return 0;
}

// Initializes and uploads graphics resources to GS VRAM
int initGraphics() {
  if (graphicsInitialized)
    return 0;
  if (font->pageCount == 0) {
    return -1;
  }
  if (setUIFont(activeUIFont) &&
      (activeUIFont == UI_FONT_DEJAVU || setUIFont(UI_FONT_DEJAVU)))
    goto fail;

  // Upload icons texture to GS
  icons = calloc(sizeof(GSTEXTURE), 1);
  if (icons == NULL ||
      decodePngMemory(icons, ICONS_PNG, SIZE_ICONS_PNG, PNG_GS_COVERAGE)) {
    goto fail;
  }
  if(!bindTextureSafe(gsGlobal,icons))goto fail;
  prepareLunaLogoTexture(&headerLogo, LUNA_WORDMARK_ALPHA, headerSilver);

  graphicsInitialized = 1;
  return 0;
fail:
  // Keep the font reservation so this context can retry after a heap failure.
  releaseGraphicsResources();
  return -1;
}

// Frees memory used by font pages and icon textures
void closeFont() {
  releaseGraphicsResources();
  fontVram = GSKIT_ALLOC_ERROR;
  fontVramSize = 0;
}

// Returns icon width
int getIconWidth(IconType iconType) { return ICONS[iconType].width; }

// Draws the icon at specified coordinates
void drawIcon(float x, float y, int z, uint64_t color, IconType iconType) {
  drawIconScaled(x, y, z, color, iconType, 1.0f);
}

static void drawIconScaledOpacity(float x, float y, int z, uint64_t color,
                                  IconType iconType, float scale, float opacity) {
  Icon icon = ICONS[iconType];
  if(opacity<=0)return;

  unsigned alpha=(unsigned)((color>>24)&255);
  color=(color&~(0xffULL<<24))|((uint64_t)(alpha*fminf(1,opacity))<<24);

  if (!bindTextureSafe(gsGlobal, icons))
    return;
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0,1,0,1,0), 0);
  gsKit_set_test(gsGlobal, GS_ATEST_OFF);
  gsKit_prim_sprite_texture(gsGlobal, icons,          // font page
                            x,                        // x1 (destination)
                            y,                        // y1
                            icon.x,                   // u1 (source texture)
                            icon.y,                   // v1
                            x + icon.width * scale,   // x2 (destination)
                            y + icon.height * scale,  // y2
                            icon.x + icon.width + 1,  // u2 (source texture)
                            icon.y + icon.height + 1, // v2
                            z, color);
  gsKit_set_test(gsGlobal, GS_ATEST_ON);
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
}

void drawIconScaled(float x, float y, int z, uint64_t color, IconType iconType, float scale) {
  // Keep controller artwork at full brightness outside the footer.
  if (iconType != ICON_ENABLED)
    color = GS_SETREG_RGBA(0x80, 0x80, 0x80, 0x80);
  drawIconScaledOpacity(x,y,z,color,iconType,scale,1);
}

// Keep the header at native resolution in both display modes. The icon
// atlas remains available if the optional wordmark cannot be bound.
static void drawHeaderLogo(float left, float top, int z, uint64_t color) {
  unsigned alpha=(color>>24)&255;
  if(!alpha)return;
  GSTEXTURE *texture=&headerLogo.texture;
  float u=1,v=1,u2=1+headerLogo.width,v2=1+headerLogo.height;
  uint64_t tint=GS_SETREG_RGBA(128,128,128,alpha);
  if(!texture->Mem || !bindTextureSafe(gsGlobal,texture)) {
    if(!icons || !bindTextureSafe(gsGlobal,icons))return;
    texture=icons;
    u=LUNA_LOGO.x+.5f;v=LUNA_LOGO.y+.5f;
    u2=LUNA_LOGO.x+LUNA_LOGO.width-.5f;
    v2=LUNA_LOGO.y+LUNA_LOGO.height-.5f;
    tint=GS_SETREG_RGBA(103,105,111,alpha);
  }
  int filter=texture->Filter;
  texture->Filter=texture==icons?GS_FILTER_LINEAR:GS_FILTER_NEAREST;
  GSTEST savedTest=*gsGlobal->Test;
  uint64_t savedBlend=gsGlobal->PrimAlpha;
  int savedAlpha=gsGlobal->PrimAlphaEnable,savedPabe=gsGlobal->PABE;
  gsKit_set_test(gsGlobal,GS_ATEST_OFF);
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal,GS_SETREG_ALPHA(0,1,0,1,0),0);
  float x=roundf(left),y=roundf(top);
  gsKit_prim_sprite_texture(gsGlobal,texture,x,y,u,v,
      x+headerLogo.width,y+headerLogo.height,u2,v2,z,tint);
  texture->Filter=filter;
  gsKit_set_primalpha(gsGlobal,savedBlend,savedPabe);
  gsGlobal->PrimAlphaEnable=savedAlpha;
  *gsGlobal->Test=savedTest;
  gsKit_set_test(gsGlobal,savedTest.ATE?GS_ATEST_ON:GS_ATEST_OFF);
}

static int drawHeaderTheme(float centerX, float top, int z, uint64_t color) {
  return !authoredTextLayout &&
      uiUndergroundLogoDraw(centerX,top,THEMED_LOGO_WIDTH,z,((color>>24)&255)/128.0f);
}

void drawLunaLogo(float centerX, float top, int z, uint64_t color, int themed) {
  if(themed && drawHeaderTheme(centerX,top,z,color))return;
  drawHeaderLogo(centerX-headerLogo.width*.5f,top,z,color);
}

void drawSettingsLunaLogo(float left, float top, int z, uint64_t color, int themed) {
  if(themed && drawHeaderTheme(left+THEMED_LOGO_WIDTH*.5f,top,z,color))return;
  drawHeaderLogo(left,top,z,color);
}

// Draws the icon in [x1,y1],[x2,y2] window.
void drawIconWindow(int x1, int y1, int x2, int y2, int z, uint64_t color, uint8_t alignment, IconType iconType) {
  Icon icon = ICONS[iconType];

  // Apply vertical alignment
  if (y2) {
    if (alignment & ALIGN_VCENTER) {
      y1 += ((y2 - y1) - icon.height) / 2;
    } else if (alignment & ALIGN_BOTTOM) {
      y1 = y2 - icon.height;
    }
  }

  // Apply horizontal alignment
  if (x2) {
    if (alignment & ALIGN_HCENTER) {
      x1 = x1 + (((x2 - x1) - icon.width) / 2);
    } else if (alignment & ALIGN_RIGHT) {
      x1 = x2 - icon.width;
    }
  }

  drawIcon(x1, y1, z, color, iconType);
}

static uint64_t fadeColor(uint64_t color,float opacity) {
  unsigned alpha=(unsigned)((color>>24)&255);
  return (color&~(0xffULL<<24))|((uint64_t)(alpha*opacity)<<24);
}

// Scale the controls around the existing footer center. The reserved height
// also determines library pagination and must stay independent of this scale.
static const float footerScale = .8f;

static void footerBounds(int *left, int *right) {
  int inset = (int)lroundf((*right - *left) * (1 - footerScale) * .5f);
  *left += inset;
  *right -= inset;
}

static int footerGap(void) {
  return (int)lroundf(6 * footerScale);
}

static int footerIconAdvance(IconType icon) {
  return (int)lroundf(getIconWidth(icon) * footerScale) + footerGap();
}

int drawSmoothTextWindow(int x1, int y1, int x2, int y2, int z, float scale,
                         uint64_t color, uint8_t alignment, const char *text) {
  const int line = (int)lroundf(getFontLineHeight() * scale);
  if (line <= 0) return y1;
  int height = line, y = y1;
  for (const char *p = text; *p; p++)
    if (*p == '\n') height += line;
  if (y2 && (alignment & ALIGN_VCENTER)) y += (y2 - y1 - height) / 2;
  else if (y2 && (alignment & ALIGN_BOTTOM)) y = y2 - height;

  // Restore the active font's sampling before returning to the rest of the UI.
  int filters[font->pageCount];
  for (int i = 0; i < font->pageCount; i++) {
    filters[i] = fontPages[i]->Filter;
    fontPages[i]->Filter = GS_FILTER_LINEAR;
  }
  while (!y2 || y + line <= y2) {
    int x = x1;
    if (x2 && (alignment & (ALIGN_HCENTER | ALIGN_RIGHT))) {
      int width = (int)ceilf(getLineDrawWidth(text) * scale);
      int space = x2 - x1 - width;
      if (space > 0) x += (alignment & ALIGN_HCENTER) ? space / 2 : space;
    }
    drawTextLineScaled(x, y, x2 ? x2 : gsGlobal->Width, z, scale, color, text);
    y += line;
    const char *next = strchr(text, '\n');
    if (!next) break;
    text = next + 1;
  }
  for (int i = 0; i < font->pageCount; i++) fontPages[i]->Filter = filters[i];
  return y;
}

int drawPromptTextWindow(int x1, int y1, int x2, int y2, int z,
                         uint64_t color, uint8_t alignment, const char *text) {
  return drawSmoothTextWindow(x1, y1, x2, y2, z, footerScale, color, alignment, text);
}

static void drawFooterIcon(int x, int top, int bottom, int z, IconType icon,
                           uint64_t labelColor, float opacity) {
  float y = (top + bottom - ICONS[icon].height * footerScale) * .5f;
  int filter = icons->Filter;
  icons->Filter = GS_FILTER_LINEAR;
  uint64_t modulation = labelColor == FooterButtonColor ? FooterButtonColor : FooterTextColor;
  drawIconScaledOpacity(x, y, z, modulation, icon, footerScale, opacity);
  icons->Filter = filter;
}

static int promptLeft(int left, int right, PromptBar bar, int index) {
  int slot = (right - left) / bar.count, start = left + index * slot;
  int end = index == bar.count - 1 ? right : start + slot;
  const ButtonPrompt *button = &bar.items[index];
  int width = footerIconAdvance(button->icon) + (int)ceilf(getLineDrawWidth(button->label) * footerScale);
  int offset = (end - start - width) / 2;
  return start + (offset < 2 ? 2 : offset);
}

void drawPromptBar(int left, int top, int right, int bottom, int z,
                   uint64_t labelColor, PromptBar bar) {
  if (right <= left || bottom <= top)
    return;
  footerBounds(&left, &right);
  if (bar.note != NULL) {
    int noteRight = bar.count > 0 ? left + (right - left) / 2 : right;
    uint64_t noteColor = labelColor == FooterButtonColor ? FooterTextColor : labelColor;
    drawPromptTextWindow(left, top, noteRight - footerGap(), bottom, z, noteColor,
                   bar.count > 0 ? ALIGN_VCENTER : ALIGN_CENTER, bar.note);
    if (bar.count == 0)
      return;
    left = noteRight;
  }
  if (bar.items == NULL || bar.count <= 0)
    return;
  int slot = (right - left) / bar.count;
  for (int i = 0; i < bar.count; i++) {
    const ButtonPrompt *prompt = &bar.items[i];
    if (prompt->label == NULL)
      continue;
    int slotRight = i == bar.count - 1 ? right : left + (i + 1) * slot;
    int x = promptLeft(left, right, bar, i);
    drawFooterIcon(x, top, bottom, z, prompt->icon, labelColor, 1);
    drawPromptTextWindow(x + footerIconAdvance(prompt->icon), top, slotRight - 2,
                   bottom, z, labelColor, ALIGN_VCENTER, prompt->label);
  }
}

static int promptMatch(PromptBar bar,IconType icon) {
  for(int i=0;i<bar.count;i++)
    if(bar.items[i].label && bar.items[i].icon==icon)return i;
  return -1;
}

static void drawPromptTransitionItem(int x,int top,int right,int bottom,int z,
                                     uint64_t color,const ButtonPrompt *from,
                                     const ButtonPrompt *to,float progress,float opacity) {
  if(opacity<=0)return;
  const ButtonPrompt *button=to?to:from;
  drawFooterIcon(x, top, bottom, z, button->icon, color, opacity);
  int textX=x+footerIconAdvance(button->icon);
  if(from && to && strcmp(from->label,to->label)) {
    drawPromptTextWindow(textX,top,right,bottom,z,fadeColor(color,opacity*(1-progress)),
                    ALIGN_VCENTER,from->label);
    drawPromptTextWindow(textX,top,right,bottom,z,fadeColor(color,opacity*progress),
                    ALIGN_VCENTER,to->label);
  } else drawPromptTextWindow(textX,top,right,bottom,z,fadeColor(color,opacity),
                          ALIGN_VCENTER,button->label);
}

void drawPromptBarTransition(int left,int top,int right,int bottom,int z,
                            uint64_t labelColor,PromptBar from,PromptBar to,
                            float progress,float opacity) {
  if(right<=left || bottom<=top || opacity<=0)return;
  footerBounds(&left,&right);
  progress=fminf(1,fmaxf(0,progress));opacity=fminf(1,opacity);
  for(int i=0;i<from.count;i++) {
    const ButtonPrompt *source=&from.items[i];
    if(!source->label)continue;
    int match=promptMatch(to,source->icon);
    float x=promptLeft(left,right,from,i);
    if(match>=0) {
      float destination=promptLeft(left,right,to,match);
      x+=(destination-x)*progress;
      drawPromptTransitionItem((int)lroundf(x),top,right,bottom,z,labelColor,
          source,&to.items[match],progress,opacity);
    } else drawPromptTransitionItem((int)lroundf(x),top,right,bottom,z,labelColor,
                                     source,NULL,0,opacity*(1-progress));
  }
  for(int i=0;i<to.count;i++) {
    const ButtonPrompt *destination=&to.items[i];
    if(!destination->label || promptMatch(from,destination->icon)>=0)continue;
    drawPromptTransitionItem((int)lroundf(promptLeft(left,right,to,i)),top,right,bottom,z,
        labelColor,NULL,destination,0,opacity*progress);
  }
}

static void menuPromptText(char *out,size_t capacity,const char *text) {
  if(!text)text="";
  size_t n=strlen(text);
  if(n>=capacity)n=capacity-1;
  while(n&&((unsigned char)text[n]&0xc0)==0x80)n--;
  memcpy(out,text,n);out[n]=0;
}
static void menuPromptCopy(MenuPromptSnapshot *out,PromptBar bar) {
  out->count=bar.items&&bar.count>0?(bar.count>MENU_PROMPT_MAX?MENU_PROMPT_MAX:bar.count):0;
  out->hasNote=bar.note!=NULL;menuPromptText(out->note,sizeof(out->note),bar.note);
  for(int i=0;i<out->count;i++) {
    menuPromptText(out->labels[i],sizeof(out->labels[i]),bar.items[i].label);
    out->items[i]=(ButtonPrompt){bar.items[i].icon,bar.items[i].label?out->labels[i]:NULL};
  }
}
static PromptBar menuPromptBar(MenuPromptSnapshot *snapshot) {
  return (PromptBar){snapshot->hasNote?snapshot->note:NULL,snapshot->items,snapshot->count};
}
static int menuPromptSame(const MenuPromptSnapshot *snapshot,PromptBar bar) {
  int count=bar.items&&bar.count>0?(bar.count>MENU_PROMPT_MAX?MENU_PROMPT_MAX:bar.count):0;
  if(snapshot->count!=count||snapshot->hasNote!=(bar.note!=NULL))return 0;
  for(int i=0;i<count;i++) {
    char label[96];menuPromptText(label,sizeof(label),bar.items[i].label);
    if(snapshot->items[i].icon!=bar.items[i].icon||
       (snapshot->items[i].label!=NULL)!=(bar.items[i].label!=NULL)||
       strcmp(snapshot->labels[i],label))return 0;
  }
  return 1;
}
void drawMenuPromptBar(MenuPromptTransition *state,int left,int top,int right,
                       int bottom,int z,uint64_t color,PromptBar bar,float opacity) {
  if(opacity<=0||right<=left||bottom<=top)return;
  uint32_t now=uiNowMs();
  if(!state->initialized||(uint32_t)(now-state->lastDraw)>300U) {
    menuPromptCopy(&state->from,(PromptBar){0});menuPromptCopy(&state->to,bar);
    state->started=now;state->initialized=1;
  } else if(!menuPromptSame(&state->to,bar)) {
    menuPromptCopy(&state->from,menuPromptBar(&state->to));menuPromptCopy(&state->to,bar);
    state->started=now;
  } else menuPromptText(state->to.note,sizeof(state->to.note),bar.note);
  state->lastDraw=now;
  unsigned elapsed=lunaAnimationElapsed(LUNA_ANIM_DIALOG,now-state->started);
  float progress=lunaNavEase(elapsed>=180U?1000:(int)(elapsed*1000U/180U))/1000.0f;
  PromptBar from=menuPromptBar(&state->from),to=menuPromptBar(&state->to);
  if(!from.note&&!to.note) {
    drawPromptBarTransition(left,top,right,bottom,z,color,from,to,progress,opacity);return;
  }
  footerBounds(&left,&right);
  int fromLeft=from.note&&from.count?left+(right-left)/2:left;
  int toLeft=to.note&&to.count?left+(right-left)/2:left;
  uint64_t noteColor=color==FooterButtonColor?FooterTextColor:color;
  if(from.note&&to.note&&!strcmp(from.note,to.note))
    drawPromptTextWindow(left,top,to.count?toLeft-footerGap():right,bottom,z,fadeColor(noteColor,opacity),
                   to.count?ALIGN_VCENTER:ALIGN_CENTER,to.note);
  else {
    if(from.note)drawPromptTextWindow(left,top,from.count?fromLeft-footerGap():right,bottom,z,
        fadeColor(noteColor,opacity*(1-progress)),from.count?ALIGN_VCENTER:ALIGN_CENTER,from.note);
    if(to.note)drawPromptTextWindow(left,top,to.count?toLeft-footerGap():right,bottom,z,
        fadeColor(noteColor,opacity*progress),to.count?ALIGN_VCENTER:ALIGN_CENTER,to.note);
  }
  for(int i=0;i<from.count;i++) {
    const ButtonPrompt *source=&from.items[i];if(!source->label)continue;
    int match=promptMatch(to,source->icon);
    float x=promptLeft(fromLeft,right,from,i);
    if(match>=0) {
      x+=(promptLeft(toLeft,right,to,match)-x)*progress;
      drawPromptTransitionItem((int)lroundf(x),top,right,bottom,z,color,source,&to.items[match],progress,opacity);
    } else drawPromptTransitionItem((int)lroundf(x),top,right,bottom,z,color,source,NULL,0,opacity*(1-progress));
  }
  for(int i=0;i<to.count;i++)if(to.items[i].label&&promptMatch(from,to.items[i].icon)<0)
    drawPromptTransitionItem((int)lroundf(promptLeft(toLeft,right,to,i)),top,right,bottom,z,
        color,NULL,&to.items[i],0,opacity*progress);
}

// Returns line height for used font
uint8_t getFontLineHeight() { return font->lineHeight; }

// Show a replacement for unsupported printable code points in psbbn-Nexus.
const BMFontChar *getGlyph(uint32_t character) {
  for (int i = 0; i < font->bucketCount; i++) {
    if ((font->buckets[i].startChar <= character) && (font->buckets[i].endChar >= character)) {
      return &font->buckets[i].chars[character - font->buckets[i].startChar];
    }
  }
  if (activeUIFont == UI_FONT_PSBBN && character >= 32 && character != '?')
    return getGlyph('?');
  return NULL;
}

static uint64_t glassTextColor(uint64_t color) {
  if (uiUndergroundIsGlass(getGlassColorPreset()) && !authoredTextLayout) {
    const int red = color & 0xFF;
    const int green = (color >> 8) & 0xFF;
    const int blue = (color >> 16) & 0xFF;
    // Keep semantic warning/error colors and authored Start-ring lettering.
    if (red > green && red > blue) return color;
    return uiUndergroundTextColor(color);
  }
  if (getGlassColorPreset() != GLASS_COLOR_CYBER)
    return color;
  const int red = color & 0xFF;
  const int green = (color >> 8) & 0xFF;
  const int blue = (color >> 16) & 0xFF;
  // Keep warning/error hues and text opacity; only neutral/cool ink is green.
  if (red > green && red > blue)
    return color;
  return glassPresetColor(red, green, blue, (color >> 24) & 0xFF);
}

// Draws glyph at specified coordinates
static void drawGlyph(const BMFontChar *glyph, float x, float y, int z, uint64_t color) {
  // Keep native glyph bounds everywhere; source UVs retain the GS sampling fix.
  gsKit_prim_sprite_texture(gsGlobal, fontPages[glyph->page],   // font page
                            x + glyph->xoffset,                 // x1 (destination)
                            y + glyph->yoffset,                 // y1
                            glyph->x,                           // u1 (source texture)
                            glyph->y,                           // v1
                            x + glyph->xoffset + glyph->width,   // x2 (destination)
                            y + glyph->yoffset + glyph->height,  // y2
                            glyph->x + glyph->width + 1,        // u2 (source texture, without +1 all characters are cut off on real hardware)
                            glyph->y + glyph->height + 1,       // v2
                            z, color);
}

static void beginFontDraw(void) {
  // Conventional source alpha: (source - destination) * alpha + destination.
  // Reject zero alpha after modulation, including a fully faded glyph.
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
  gsGlobal->Test->ATST = 6; // GREATER
  gsGlobal->Test->AREF = 0;
  gsGlobal->Test->AFAIL = 0;
  gsKit_set_test(gsGlobal, GS_ATEST_ON);
}

#include "menu_text.inc"

// Draws the text with specified max dimensions relative to x and y
// Returns the bottom Y coordinate of the last line that can be used to draw the next text
int drawText(int x, int y, int z, int maxWidth, int maxHeight, uint64_t color, const char *text) {
  if (!quickMenuTextColor) color = glassTextColor(color);
  int curX = x;
  const BMFontChar *glyph;
  const int previousAlphaTest = gsGlobal->Test->ATST;
  const int previousAlphaReference = gsGlobal->Test->AREF;
  const int previousAlphaFail = gsGlobal->Test->AFAIL;

  // Transparent font-atlas texels must be rejected rather than merely blended.
  // Otherwise their invisible quads still write depth and appear as boxes when
  // animated artwork passes behind text.
  beginFontDraw();

  int curHeight = 0;
  const char *cursor = text;
  while (*cursor) {
    uint32_t character = lunaUTF8Next(&cursor);
    if (character == '\n') {
      curX = x;
      curHeight += font->lineHeight;
      continue;
    }

    if (maxWidth && (curX > maxWidth)) {
      continue;
    }

    glyph = getGlyph(character);
    if (glyph == NULL) {
      continue;
    }

    if (maxHeight && ((curHeight + font->lineHeight) > maxHeight)) {
      break;
    }

    drawGlyph(glyph, curX, y + curHeight, z, color);
    curX += glyph->xadvance;

    // Account for kerning if kernings are present and next char is not a null terminator
    if (authoredTextLayout && glyph->kernings && (*cursor != '\0')) {
      const char *next = cursor;
      uint32_t nextCharacter = lunaUTF8Next(&next);
      for (int k = 0; k < glyph->kerningsCount; k++) {
        if (glyph->kernings[k].secondChar == nextCharacter) {
          curX += glyph->kernings[k].amount;
        }
      }
    }
  }

  // Reset alpha
  gsGlobal->Test->ATST = previousAlphaTest;
  gsGlobal->Test->AREF = previousAlphaReference;
  gsGlobal->Test->AFAIL = previousAlphaFail;
  gsKit_set_test(gsGlobal, GS_ATEST_ON);
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);

  return (y + curHeight + font->lineHeight);
}

// Orbit and Scroll use unkerned library text. Remember the last complete
// character that leaves room for "..." while testing the full title once.
void formatPSBBNTitle(const char *source, char destination[LIBRARY_TITLE_BYTES], int maxWidth) {
  static const BMFont *measuredFont;
  static int dots;
  if (measuredFont != font) {
    const BMFontChar *dot = getGlyph('.');
    dots = dot ? 3 * dot->xadvance : 0;
    measuredFont = font;
  }
  const char *cursor = source;
  size_t fit = 0;
  int width = 0;
  while (*cursor && *cursor != '\n') {
    const BMFontChar *glyph = getGlyph(lunaUTF8Next(&cursor));
    if (glyph) width += glyph->xadvance;
    size_t bytes = cursor - source;
    if (width > maxWidth || bytes >= LIBRARY_TITLE_BYTES) {
      memcpy(destination, source, fit);
      if (dots <= maxWidth) memcpy(destination + fit, "...", sizeof("..."));
      else destination[0] = '\0';
      return;
    }
    if (width + dots <= maxWidth && bytes <= LIBRARY_TITLE_BYTES - sizeof("...")) fit = bytes;
  }
  size_t bytes = cursor - source;
  memcpy(destination, source, bytes);
  destination[bytes] = '\0';
}

// Gets the line width for the first line in text
float getLineWidth(const char *text) {
  float lineWidth = 0;
  const BMFontChar *glyph;
  const char *cursor = text;
  while (*cursor) {
    uint32_t character = lunaUTF8Next(&cursor);
    if (character == '\n') {
      return lineWidth;
    }

    glyph = getGlyph(character);
    if (glyph == NULL) {
      continue;
    }

    lineWidth += glyph->xadvance;
    // Account for kerning
    if (authoredTextLayout && glyph->kernings && (*cursor != '\0')) {
      const char *next = cursor;
      uint32_t nextCharacter = lunaUTF8Next(&next);
      for (int k = 0; k < glyph->kerningsCount; k++) {
        if (glyph->kernings[k].secondChar == nextCharacter) {
          lineWidth += glyph->kernings[k].amount;
        }
      }
    }
  }
  return lineWidth;
}

float getLineDrawWidth(const char *text) {
  float pen = 0, extent = 0;
  const char *cursor = text;
  while (*cursor) {
    uint32_t character = lunaUTF8Next(&cursor);
    if (character == '\n') break;
    const BMFontChar *glyph = getGlyph(character);
    if (!glyph) continue;
    float right = pen + glyph->xoffset + glyph->width;
    if (right > extent) extent = right;
    pen += glyph->xadvance;
    if (authoredTextLayout && glyph->kernings && *cursor) {
      const char *next = cursor;
      uint32_t nextCharacter = lunaUTF8Next(&next);
      for (int k = 0; k < glyph->kerningsCount; k++)
        if (glyph->kernings[k].secondChar == nextCharacter)
          pen += glyph->kernings[k].amount;
    }
  }
  return extent > pen ? extent : pen;
}

// Draws the text in [x1,y1],[x2,y2] window.
// Doesn't draw the glyphs that do not fit in the set window.
// Returns the bottom Y coordinate of the last line that can be used to draw the next text.
// Use the faster drawText method if window limits are not important.
int drawTextWindow(int x1, int y1, int x2, int y2, int z, uint64_t color, uint8_t alignment, const char *text) {
  if (!quickMenuTextColor) color = glassTextColor(color);
  if (!x2 && !y2) {
    // If window limits are not set, use faster drawing function
    return drawText(x1, y1, z, 0, 0, color, text);
  }
  float curX = x1;
  float curY = y1;
  const int previousAlphaTest = gsGlobal->Test->ATST;
  const int previousAlphaReference = gsGlobal->Test->AREF;
  const int previousAlphaFail = gsGlobal->Test->AFAIL;

  // Determine text height
  int maxHeight = font->lineHeight;
  for (int i = 0; text[i] != '\0'; i++) {
    if (text[i] == '\n')
      maxHeight += font->lineHeight;
  }

  // Apply vertical alignment if text fits within set y2
  if (y2) {
    if ((alignment & ALIGN_VCENTER) && (maxHeight < y2)) {
      curY += ((y2 - y1) - maxHeight) / 2;
    } else if ((alignment & ALIGN_BOTTOM) && (maxHeight < y2)) {
      curY = y2 - maxHeight;
    }
  }

  // Reject fully transparent atlas texels so glyph bounds cannot mask moving
  // artwork through depth writes.
  beginFontDraw();

  // Get the width of the first line
  int lineWidth = getLineWidth(text);
  // Determine line offset according to alignment
  if (x2) {
    if (alignment & ALIGN_HCENTER) {
      curX = x1 + (((x2 - x1) - lineWidth) / 2);
    } else if (alignment & ALIGN_RIGHT) {
      curX = x2 - lineWidth;
    }
  }

  const BMFontChar *glyph;
  const char *cursor = text;
  while (*cursor) {
    uint32_t character = lunaUTF8Next(&cursor);
    if (character == '\n') {
      curX = x1;
      curY += font->lineHeight;
      // Get the width of the next line
      lineWidth = getLineWidth(cursor);
      // Set line offset according to alignment
      if (x2) {
        if (alignment & ALIGN_HCENTER) {
          curX = x1 + (((x2 - x1) - lineWidth) / 2);
        } else if (alignment & ALIGN_RIGHT) {
          curX = x2 - lineWidth;
        }
      }
      continue;
    }

    glyph = getGlyph(character);
    if (glyph == NULL) {
      continue;
    }

    if (y2 && ((curY + font->lineHeight) > y2)) {
      // If window bottom border has been reached, break
      break;
    }

    // Skip drawing glyph if doesn't fit in the window
    if (!((curY < y1) || (curX < x1) || (x2 && (curX + 1 >= x2)))) {
      drawGlyph(glyph, curX, curY, z, color);
    }

    curX += glyph->xadvance;
    // Account for kerning if kernings are present and next char is not a null terminator
    if (authoredTextLayout && glyph->kernings && (*cursor != '\0')) {
      const char *next = cursor;
      uint32_t nextCharacter = lunaUTF8Next(&next);
      for (int k = 0; k < glyph->kerningsCount; k++) {
        if (glyph->kernings[k].secondChar == nextCharacter) {
          curX += glyph->kernings[k].amount;
        }
      }
    }
  }

  // Reset alpha
  gsGlobal->Test->ATST = previousAlphaTest;
  gsGlobal->Test->AREF = previousAlphaReference;
  gsGlobal->Test->AFAIL = previousAlphaFail;
  gsKit_set_test(gsGlobal, GS_ATEST_ON);
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);

  return curY + font->lineHeight;
}

int getQuickMenuTextWidth(const char *text) {
  int pen = 0, extent = 0;
  const char *cursor = text;
  while (*cursor) {
    uint32_t character = lunaUTF8Next(&cursor);
    if (character == '\n') break;
    const BMFontChar *glyph = getGlyph(character);
    if (!glyph) continue;
    int right = pen + glyph->xoffset + glyph->width;
    if (right > extent) extent = right;
    pen += glyph->xadvance;
  }
  return extent > pen ? extent : pen;
}

int drawQuickMenuTextWindow(int x1, int y1, int x2, int y2, int z,
                            uint64_t color, uint8_t alignment, const char *text) {
  char fitted[512];
  /* Fit using the same unkerned advances and glyph bounds as 3.1.3. */
  if (x2 && getQuickMenuTextWidth(text) > x2 - x1) {
    if (getQuickMenuTextWidth("...") > x2 - x1) return y1 + font->lineHeight;
    const char *cursor = text;
    size_t best = 0;
    memcpy(fitted, "...", 4);
    while (*cursor && *cursor != '\n') {
      lunaUTF8Next(&cursor);
      size_t length = (size_t)(cursor - text);
      if (length > sizeof(fitted) - 4) break;
      memcpy(fitted, text, length);
      memcpy(fitted + length, "...", 4);
      if (getQuickMenuTextWidth(fitted) > x2 - x1) break;
      best = length;
    }
    memcpy(fitted, text, best);
    memcpy(fitted + best, "...", 4);
    text = fitted;
  }
  const int previous = quickMenuTextColor;
  const int previousLayout = setAuthoredTextLayout(0);
  quickMenuTextColor = 1;
  const int bottom = drawTextWindow(x1, y1, x2, y2, z, color, alignment, text);
  quickMenuTextColor = previous;
  setAuthoredTextLayout(previousLayout);
  return bottom;
}

void drawTextLineNative(int x, int y, int right, int z,
                        uint64_t color, const char *text) {
  color = glassTextColor(color);
  drawQuickMenuTextWindow(x, y, right, y + getFontLineHeight(), z,
                          color, ALIGN_LEFT, text);
}

void drawTextLineScaled(int x, int y, int right, int z, float scale,
                        uint64_t color, const char *text) {
  color = glassTextColor(color);
  const int previousAlphaTest = gsGlobal->Test->ATST;
  const int previousAlphaReference = gsGlobal->Test->AREF;
  const int previousAlphaFail = gsGlobal->Test->AFAIL;
  float curX = x;
  beginFontDraw();
  const char *cursor = text;
  while (*cursor) {
    uint32_t character = lunaUTF8Next(&cursor);
    if (character == '\n') break;
    const BMFontChar *glyph = getGlyph(character);
    if (!glyph) continue;
    float left = curX + glyph->xoffset * scale;
    float top = y + glyph->yoffset * scale;
    if (left + glyph->width * scale > right) break;
    gsKit_prim_sprite_texture(gsGlobal, fontPages[glyph->page],
        left, top, glyph->x, glyph->y,
        left + glyph->width * scale, top + glyph->height * scale,
        glyph->x + glyph->width + 1, glyph->y + glyph->height + 1, z, color);
    curX += glyph->xadvance * scale;
    if (authoredTextLayout && glyph->kernings && *cursor) {
      const char *next = cursor;
      uint32_t nextCharacter = lunaUTF8Next(&next);
      for (int k = 0; k < glyph->kerningsCount; k++)
        if (glyph->kernings[k].secondChar == nextCharacter)
          curX += glyph->kernings[k].amount * scale;
    }
  }
  gsGlobal->Test->ATST = previousAlphaTest;
  gsGlobal->Test->AREF = previousAlphaReference;
  gsGlobal->Test->AFAIL = previousAlphaFail;
  gsKit_set_test(gsGlobal, GS_ATEST_ON);
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
}

#include "library_counter.inc"

void drawTextLineScaledCrisp(int x, int y, int right, int z, float scale,
                        uint64_t color, const char *text) {
  color = glassTextColor(color);
  const int previousAlphaTest = gsGlobal->Test->ATST;
  const int previousAlphaReference = gsGlobal->Test->AREF;
  const int previousAlphaFail = gsGlobal->Test->AFAIL;
  float curX = x;
  beginFontDraw();
  const char *cursor = text;
  while (*cursor) {
    uint32_t character = lunaUTF8Next(&cursor);
    if (character == '\n') break;
    const BMFontChar *glyph = getGlyph(character);
    if (!glyph) continue;
    float left = curX + glyph->xoffset * scale;
    float top = y + glyph->yoffset * scale;
    if (left + glyph->width * scale > right) break;
    float endX=left+glyph->width*scale,endY=top+glyph->height*scale;
    GSTEXTURE *page=fontPages[glyph->page];
    int savedFilter=page->Filter;
    {
      // Snap native glyph bounds to the pixel grid without adding padding.
      endX=roundf(endX);endY=roundf(endY);
      left=roundf(left);top=roundf(top);
      page->Filter=GS_FILTER_NEAREST;
    }
    gsKit_prim_sprite_texture(gsGlobal, page,
        left, top, glyph->x, glyph->y,
        endX, endY,
        glyph->x + glyph->width + 1, glyph->y + glyph->height + 1, z, color);
    page->Filter=savedFilter;
    curX += glyph->xadvance * scale;
    if (glyph->kernings && *cursor) {
      const char *next = cursor;
      uint32_t nextCharacter = lunaUTF8Next(&next);
      for (int k = 0; k < glyph->kerningsCount; k++)
        if (glyph->kernings[k].secondChar == nextCharacter)
          curX += glyph->kernings[k].amount * scale;
    }
  }
  gsGlobal->Test->ATST = previousAlphaTest;
  gsGlobal->Test->AREF = previousAlphaReference;
  gsGlobal->Test->AFAIL = previousAlphaFail;
  gsKit_set_test(gsGlobal, GS_ATEST_ON);
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
}

#include "about_luna.inc"

typedef struct {
  const uint8_t *data;
  size_t remaining;
} PngBuffer;

static void readPngBuffer(png_structp png, png_bytep output, png_size_t count) {
  PngBuffer *input = png_get_io_ptr(png);
  if (count > input->remaining)
    png_error(png, "Truncated PNG");
  memcpy(output, input->data, count);
  input->data += count;
  input->remaining -= count;
}

// Decode to 32-bit RGBA. Callers bind the texture after any resizing or edits.
// Code based on gsToolkit.
static int decodePngMemory(GSTEXTURE *texture, const void *buf, size_t size, PngAlphaMode mode) {
  if (texture == NULL || buf == NULL || size == 0)
    return -1;
  PngBuffer input = {buf, size};
  png_structp png_ptr;
  png_infop info_ptr;
  png_uint_32 width, height;
  // These owners must survive libpng's longjmp on malformed/truncated input.
  png_bytep volatile pixelBuffer = NULL;
  png_bytep *volatile row_pointers = NULL;

  int row, bit_depth, color_type, interlace_type;

  png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, (png_voidp)NULL, NULL, NULL);

  if (!png_ptr)
    return -1;

  info_ptr = png_create_info_struct(png_ptr);

  if (!info_ptr) {
    png_destroy_read_struct(&png_ptr, (png_infopp)NULL, (png_infopp)NULL);
    return -1;
  }

  if (setjmp(png_jmpbuf(png_ptr))) {
    goto failed;
  }

  png_set_read_fn(png_ptr, &input, readPngBuffer);
  png_read_info(png_ptr, info_ptr);
  png_get_IHDR(png_ptr, info_ptr, &width, &height, &bit_depth, &color_type, &interlace_type, NULL, NULL);

  if (bit_depth == 16)
    png_set_strip_16(png_ptr);

  // OPL Manager's GameArt database uses indexed (palette) PNGs. Normalize
  // those, plus the other common PNG color types, before reading rows so the
  // texture upload always receives four bytes per pixel.
  if (color_type == PNG_COLOR_TYPE_PALETTE)
    png_set_palette_to_rgb(png_ptr);
  else if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
    png_set_expand_gray_1_2_4_to_8(png_ptr);

  if (png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS))
    png_set_tRNS_to_alpha(png_ptr);

  if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
    png_set_gray_to_rgb(png_ptr);

  // Opaque images can get the final alpha directly from libpng.
  const int hasAlpha = (color_type == PNG_COLOR_TYPE_RGBA || color_type == PNG_COLOR_TYPE_GRAY_ALPHA ||
                        png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS));
  if (!hasAlpha)
    png_set_filler(png_ptr, mode == PNG_GS_COVERAGE ? 128 : 0, PNG_FILLER_AFTER);

  png_set_interlace_handling(png_ptr);
  png_read_update_info(png_ptr, info_ptr);

  if (png_get_channels(png_ptr, info_ptr) != 4)
    goto failed;

  // Limit dimensions to the GS texture range before its integer size math.
  if (width == 0 || height == 0 || width > 1024 || height > 1024 ||
      png_get_rowbytes(png_ptr, info_ptr) != (size_t)width * 4)
    png_error(png_ptr, "Unsupported PNG dimensions");
  pixelBuffer = memalign(128, gsKit_texture_size(width, height, GS_PSM_CT32));
  if (pixelBuffer == NULL)
    png_error(png_ptr, "Out of memory for PNG pixels");
  row_pointers = calloc(height, sizeof(png_bytep));
  if (row_pointers == NULL)
    png_error(png_ptr, "Out of memory for PNG rows");
  // Decode straight into the DMA buffer. Per-row copies doubled peak pixel
  // memory and fragmented the EE heap during sustained Collection scrolling.
  for (row = 0; row < height; row++)
    row_pointers[row] = pixelBuffer + (size_t)row * width * 4;

  png_read_image(png_ptr, row_pointers);
  png_read_end(png_ptr, NULL);

  if (hasAlpha) {
    const size_t count = (size_t)width * height;
    png_bytep pixels = pixelBuffer;
    if (mode == PNG_GS_COVERAGE) {
      for (size_t i = 0; i < count; i++)
        pixels[4 * i + 3] = pixels[4 * i + 3] * 128 / 255;
    } else {
      for (size_t i = 0; i < count; i++)
        pixels[4 * i + 3] = 128 - pixels[4 * i + 3] * 128 / 255;
    }
  }

  free(row_pointers);
  png_destroy_read_struct(&png_ptr, &info_ptr, (png_infopp)NULL);

  // Publish only complete artwork so a failed job never exposes freed pixels.
  texture->Width = width;
  texture->Height = height;
  texture->VramClut = 0;
  texture->Clut = NULL;
  texture->PSM = GS_PSM_CT32;
  texture->Filter = GS_FILTER_NEAREST;
  texture->Mem = (u32 *)pixelBuffer;

  return 0;

failed:
  free(row_pointers);
  free(pixelBuffer);
  png_destroy_read_struct(&png_ptr, &info_ptr, (png_infopp)NULL);
  return -1;
}

// Match fileXio's 16 KiB transfer buffer and keep DMA destinations aligned.
static void *readAlignedPNG(const char *path, size_t *size, const volatile int *cancelled) {
  enum { CHUNK = 16 * 1024, ALIGNMENT = 64 };
  int fd = open(path, O_RDONLY);
  if (fd < 0)
    return NULL;

  uint8_t *buffer = NULL;
  off_t length = lseek(fd, 0, SEEK_END);
  if (length <= 0 || (uintmax_t)length > SIZE_MAX - (ALIGNMENT - 1) ||
      lseek(fd, 0, SEEK_SET) != 0)
    goto failed;

  // A short read can leave the next destination between cache lines.
  buffer = memalign(ALIGNMENT, (size_t)length + ALIGNMENT - 1);
  if (buffer == NULL)
    goto failed;
  for (size_t done = 0; done < (size_t)length;) {
    if (cancelled != NULL && *cancelled)
      goto failed;
    size_t count = (size_t)length - done;
    if (count > CHUNK)
      count = CHUNK;
    size_t aligned = (done + ALIGNMENT - 1) & ~(size_t)(ALIGNMENT - 1);
    ssize_t n = read(fd, buffer + aligned, count);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      goto failed;
    if (aligned != done)
      memmove(buffer + done, buffer + aligned, (size_t)n);
    done += (size_t)n;
  }
  close(fd);
  *size = (size_t)length;
  return buffer;

failed:
  close(fd);
  free(buffer);
  return NULL;
}

static void *readBufferedPNG(const char *path, size_t *size) {
  FILE *file = fopen(path, "rb");
  void *buffer;
  long fileSize;

  if (file == NULL) {
    return NULL;
  }
  if (fseek(file, 0, SEEK_END) != 0 || (fileSize = ftell(file)) <= 0 || fseek(file, 0, SEEK_SET) != 0) {
    fclose(file);
    return NULL;
  }

  buffer = malloc(fileSize);
  if (buffer == NULL || fread(buffer, 1, fileSize, file) != (size_t)fileSize) {
    free(buffer);
    fclose(file);
    return NULL;
  }
  fclose(file);
  *size = (size_t)fileSize;
  return buffer;
}

static int loadPNGTextureRGBAInternal(GSGLOBAL *gsGlobal, GSTEXTURE *texture,
                                      const char *path, int upload, int fitVram,
                                      int directRead, const volatile int *cancelled) {
  if (cancelled != NULL && *cancelled)
    return -1;
  size_t fileSize;
  void *buffer = directRead ? readAlignedPNG(path, &fileSize, cancelled) : readBufferedPNG(path, &fileSize);
  if (buffer == NULL)
    return -1;
  if (cancelled != NULL && *cancelled) {
    free(buffer);
    return -1;
  }
  int result = decodePngMemory(texture, buffer, fileSize, PNG_GS_INVERSE);
  if (result == 0 &&
      ((cancelled != NULL && *cancelled) ||
       (fitVram && fitTextureToVram(gsGlobal, texture) < 0) ||
       (upload && !bindTextureSafe(gsGlobal, texture)))) {
    free(texture->Mem);
    texture->Mem = NULL;
    result = -1;
  }
  free(buffer);
  return result;
}

// Disc labels and game logos use the same aligned reads as library covers.
int loadPNGTextureRGBA(GSGLOBAL *gsGlobal, GSTEXTURE *texture, const char *path) {
  return loadPNGTextureRGBAInternal(gsGlobal, texture, path, 1, 1, 1, NULL);
}

int decodePNGTextureRGBA(GSGLOBAL *gsGlobal, GSTEXTURE *texture, const char *path) {
  return loadPNGTextureRGBAInternal(gsGlobal, texture, path, 0, 1, 1, NULL);
}

int decodeEmbeddedPNGTextureRGBA(GSTEXTURE *texture, const void *data, size_t size) {
  return decodePngMemory(texture, data, size, PNG_GS_COVERAGE);
}

int decodePNGTextureForQuickPlay(GSTEXTURE *texture, const char *path) {
  return loadPNGTextureRGBAInternal(NULL, texture, path, 0, 0, 0, NULL);
}

int decodeCoverPNGTextureRGBA(GSGLOBAL *gsGlobal, GSTEXTURE *texture,
                              const char *path, const volatile int *cancelled) {
  return loadPNGTextureRGBAInternal(gsGlobal, texture, path, 0, 1, 1, cancelled);
}
