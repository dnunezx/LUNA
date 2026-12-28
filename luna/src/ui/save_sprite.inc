// PS1 save icons. Keep all frames in one strip so both views can share it.
#include "ui/texture_budget.h"
#include <malloc.h>

enum { SAVE_SPRITE_SLOTS = 15 };
static GSTEXTURE saveSpriteTextures[SAVE_SPRITE_SLOTS];
static GSTEXTURE savePreviewStrip;
static const GSTEXTURE *savePreviewSource;

// Called between frames after the browser has submitted its draw queue.
static void saveSpriteRelease(GSTEXTURE *texture) {
  if (texture == savePreviewSource)
    savePreviewSource = NULL;
  if (!texture->Mem)
    return;
  if (texture->Vram && gsGlobal)
    gsKit_TexManager_free(gsGlobal, texture);
  free(texture->Mem);
  memset(texture, 0, sizeof(*texture));
}

static void saveSpriteFree(void) {
  for (int i = 0; i < SAVE_SPRITE_SLOTS; ++i)
    saveSpriteRelease(&saveSpriteTextures[i]);
  saveSpriteRelease(&savePreviewStrip);
}

static int saveSpriteLoad(int slot, const unsigned char *data, int len) {
  if ((unsigned)slot >= SAVE_SPRITE_SLOTS)
    return 0;
  GSTEXTURE *texture = &saveSpriteTextures[slot];
  saveSpriteRelease(texture);
  if (!data || len < 128 || data[0] != 'S' || data[1] != 'C')
    return 0;
  int frames = data[2] & 3;
  if (!frames || len < 128 + frames * 128)
    return 0;

  uint32_t palette[16];
  for (int i = 0; i < 16; ++i) {
    unsigned color = data[96 + i*2] | (data[97 + i*2] << 8);
    // Only 0x0000 is transparent. Preserve opaque black (0x8000).
    unsigned rgb = ((color & 31) << 3) | ((color & 992) << 6) |
                   ((color & 31744) << 9);
    palette[i] = color ? 0x80000000u | rgb | ((rgb >> 5) & 0x070707u) : 0;
  }
  uint32_t *pixels = memalign(128, frames * 256 * sizeof(*pixels));
  if (!pixels)
    return 0;
  for (int i = 0; i < frames * 128; ++i) {
    unsigned pair = data[128 + i];
    pixels[i*2] = palette[pair & 15];
    pixels[i*2 + 1] = palette[pair >> 4];
  }
  texture->Width = 16;
  texture->Height = frames * 16;
  texture->PSM = GS_PSM_CT32;
  texture->Filter = GS_FILTER_NEAREST;
  texture->Mem = (void *)pixels;
  return 1;
}

static void saveSpriteTile(int slot, float cx, float cy, float size, float elapsedSeconds,
                           float opacity, float light) {
  if ((unsigned)slot >= SAVE_SPRITE_SLOTS || size <= 0 || opacity <= 0)
    return;
  int modulation = opacity >= 1 ? 128 : (int)(opacity * 128 + .5f);
  int rgb = (int)(light * 128 + .5f);
  if (!modulation)
    return;
  GSTEXTURE *texture = &saveSpriteTextures[slot];
  if (!bindTextureSafe(gsGlobal, texture))
    return;
  // Nexus holds each two-frame image for 15 ticks, three-frame images for 10.
  int frames = texture->Height / 16;
  int frame = (int)(elapsedSeconds * (frames == 2 ? 4.0f : 6.0f)) % frames;
  float x = roundf(cx - size * 0.5f), y = roundf(cy - size * 0.5f);
  uint64_t blend = gsGlobal->PrimAlpha;
  int alpha = gsGlobal->PrimAlphaEnable, pabe = gsGlobal->PABE;
  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0,1,0,1,0), 0);
  gsKit_prim_sprite_texture(gsGlobal, texture, x, y, 0, frame * 16,
      x + size, y + size, 16, (frame + 1) * 16, 6, GS_SETREG_RGBA(rgb,rgb,rgb,modulation));
  gsKit_set_primalpha(gsGlobal, blend, pabe);
  gsGlobal->PrimAlphaEnable = alpha;
}

// Duplicate each texel before linear sampling. This softens only the narrow
// transition between pixels, keeping the original sprite crisp as it turns.
// One expanded strip for the selected icon costs at most 48 KiB.
static GSTEXTURE *saveSpritePreviewStrip(GSTEXTURE *source) {
  if (savePreviewSource != source) {
    // The transfer draws both copies from the same slot. A source change
    // only occurs between frames, after the last draw has finished.
    saveSpriteRelease(&savePreviewStrip);
    savePreviewSource = source;
    uint32_t *pixels = memalign(128, 64 * 4 * source->Height * sizeof(*pixels));
    if (pixels) {
      const uint32_t *in = (const uint32_t *)source->Mem;
      for (int y = 0; y < source->Height * 4; y++)
        for (int x = 0; x < 64; x++)
          pixels[y*64+x] = in[(y/4)*16+x/4];
      savePreviewStrip = (GSTEXTURE){.Width=64,.Height=source->Height*4,
          .PSM=GS_PSM_CT32,.Filter=GS_FILTER_LINEAR,.Mem=(void *)pixels};
    }
  }
  if (savePreviewStrip.Mem && bindTextureSafe(gsGlobal,&savePreviewStrip))
    return &savePreviewStrip;
  return bindTextureSafe(gsGlobal,source) ? source : NULL;
}

static void saveSpriteTransfer(int slot,float cx,float cy,float size,float seconds,
                               float phase,float opacity) {
  if ((unsigned)slot >= SAVE_SPRITE_SLOTS || size <= 0 || opacity <= 0 || !saveSpriteTextures[slot].Mem)
    return;
  int modulation = opacity >= 1 ? 128 : (int)(opacity * 128 + .5f);
  if (!modulation) return;
  GSTEXTURE *texture = saveSpritePreviewStrip(&saveSpriteTextures[slot]);
  if (!texture) return;
  int frames = texture->Height / texture->Width;
  int frame = (int)(seconds * (frames == 2 ? 4.0f : 6.0f)) % frames;
  // Nexus rocks the PS1 block in X and Y. Local Z half-depth is 1/5 of
  // the half-width. Orthographic projection keeps the face one affine quad.
  float pitch=.2f*cosf(2*phase),yaw=.2f*cosf(phase)-.1f;
  float sx=sinf(pitch),sy=sinf(yaw),cxr=cosf(pitch),cyr=cosf(yaw);
  float half=size*.46f,w=half*cyr,h=half*cxr,skew=half*sx*sy;
  float zx=half*.2f*sy*cxr,zy=half*.2f*sx;
  float x=cx+zx,y=cy+zy,dx=-2*zx,dy=-2*zy;
  uint64_t blend=gsGlobal->PrimAlpha;
  int alpha=gsGlobal->PrimAlphaEnable,pabe=gsGlobal->PABE;
  gsGlobal->PrimAlphaEnable=GS_SETTING_ON;
  gsKit_set_primalpha(gsGlobal,GS_SETREG_ALPHA(0,1,0,1,0),0);

  // Adjacent walls share the exact projected corners with the front face.
  uint64_t dark=GS_SETREG_RGBA(22,24,29,modulation),rim=GS_SETREG_RGBA(76,79,88,modulation);
  float side=x+(dx>0?w:-w);
  gsKit_prim_quad_gouraud(gsGlobal,side+skew,y-h,side-skew,y+h,
      side+skew+dx,y-h+dy,side-skew+dx,y+h+dy,6,rim,dark,dark,dark);
  float edgeX=x+(dy>0?-skew:skew),edgeY=y+(dy>0?h:-h);
  uint64_t edge=dy>0?dark:rim;
  gsKit_prim_quad_gouraud(gsGlobal,edgeX-w,edgeY,edgeX+w,edgeY,
      edgeX-w+dx,edgeY+dy,edgeX+w+dx,edgeY+dy,6,edge,edge,dark,dark);

  // Sample inside the current frame so filtering never touches its neighbors.
  float pad=texture->Filter==GS_FILTER_LINEAR?.5f:.0625f;
  float u=texture->Width-pad,v=frame*texture->Width;
  gsKit_prim_quad_texture(gsGlobal,texture,
      x-w+skew,y-h,pad,v+pad, x+w+skew,y-h,u,v+pad,
      x-w-skew,y+h,pad,v+u,   x+w-skew,y+h,u,v+u,
      6,GS_SETREG_RGBA(128,128,128,modulation));
  gsKit_set_primalpha(gsGlobal,blend,pabe);
  gsGlobal->PrimAlphaEnable=alpha;
}

static void saveSpritePreview(int slot,float cx,float cy,float size,float elapsedSeconds,
                              float phase) {
  saveSpriteTransfer(slot,cx,cy,size,elapsedSeconds,phase,1);
}
