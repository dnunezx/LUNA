// Original LUNA code: Danny Nunez (dnunezx) 2026
#include "ui/view_internal.h"
#include <math.h>
#include <stdlib.h>

enum {
  FRAME_SIZE = 256,
  INSERT_LEFT = 42,
  INSERT_TOP = 27,
  INSERT_SIZE = 197
};

extern const uint8_t collectionFramePng[], collectionFramePngEnd[];
static GSTEXTURE frame;
static int frameEnabled;
static int frameLoadAttempted;

void releaseCollectionPs1Frame(void) {
  if (frame.Vram)
    gsKit_TexManager_free(gsGlobal, &frame);
  free(frame.Mem);
  frame = (GSTEXTURE){0};
  frameLoadAttempted = 0;
}

void setCollectionPs1Frame(int enabled) {
  frameEnabled = enabled != 0;
  if (!frameEnabled)
    releaseCollectionPs1Frame();
}

static void softenFrameSilhouette(GSTEXTURE *texture) {
  // The template has an opaque black fringe outside the case rim. Fade just
  // the rounded outer edge so it blends with the background at larger sizes.
  const float left = 4.5f, right = 252.5f, top = 12.5f, bottom = 240.5f;
  const float radius = 13.0f, feather = 3.0f;
  const float inner = radius - feather;
  float dxSquared[FRAME_SIZE];
  for (int x = 0; x < FRAME_SIZE; x++) {
    float px = x + 0.5f;
    float dx = fmaxf(0.0f, fmaxf(left + radius - px, px - (right - radius)));
    dxSquared[x] = dx * dx;
  }

  uint8_t *rgba = (uint8_t *)texture->Mem;
  for (int y = 0; y < FRAME_SIZE; y++) {
    float py = y + 0.5f;
    float dy = fmaxf(0.0f, fmaxf(top + radius - py, py - (bottom - radius)));
    float dySquared = dy * dy;
    for (int x = 0; x < FRAME_SIZE; x++) {
      float distanceSquared = dxSquared[x] + dySquared;
      if (distanceSquared <= inner * inner)
        continue;
      uint8_t *alpha = &rgba[(y * FRAME_SIZE + x) * 4 + 3];
      if (distanceSquared >= radius * radius) {
        *alpha = 0;
        continue;
      }
      float coverage = (radius - sqrtf(distanceSquared)) / feather;
      coverage = coverage * coverage * (3.0f - 2.0f * coverage);
      *alpha = (uint8_t)(*alpha * coverage + 0.5f);
    }
  }
}

static int bindCollectionFrame(void) {
  if (!frameLoadAttempted) {
    frameLoadAttempted = 1;
    size_t size = (uintptr_t)collectionFramePngEnd - (uintptr_t)collectionFramePng;
    if (decodeEmbeddedPNGTextureRGBA(&frame, collectionFramePng, size))
      return 0;
    if (frame.Width != FRAME_SIZE || frame.Height != FRAME_SIZE) {
      releaseCollectionPs1Frame();
      frameLoadAttempted = 1;
      return 0;
    }
    softenFrameSilhouette(&frame);
    frame.Filter = GS_FILTER_LINEAR;
    frame.Delayed = 1;
  }
  return bindTextureSafe(gsGlobal, &frame);
}

typedef struct { float left, top, right, bottom; } JacketRect;

static void drawJacketRegion(GSTEXTURE *texture, const float corners[4][2],
                             JacketRect position, JacketRect uv, int z, uint64_t color) {
  float points[4][2];
  for (int i = 0; i < 4; i++) {
    float u = i & 1 ? position.right : position.left;
    float v = i & 2 ? position.bottom : position.top;
    for (int axis = 0; axis < 2; axis++) {
      float top = corners[0][axis] + u * (corners[1][axis] - corners[0][axis]);
      float bottom = corners[2][axis] + u * (corners[3][axis] - corners[2][axis]);
      points[i][axis] = top + v * (bottom - top);
    }
  }

  float width = texture->Width - 1, height = texture->Height - 1;
  gsKit_prim_quad_texture(gsGlobal, texture,
      points[0][0], points[0][1], uv.left * width, uv.top * height,
      points[1][0], points[1][1], uv.right * width, uv.top * height,
      points[2][0], points[2][1], uv.left * width, uv.bottom * height,
      points[3][0], points[3][1], uv.right * width, uv.bottom * height,
      z, color);
}

int drawCollectionFramedCover(GSTEXTURE *cover, TargetPlatform platform,
                              const float corners[4][2], int z, uint64_t color) {
  if (!frameEnabled || platform != TARGET_PS1 || !bindCollectionFrame())
    return 0;

  const JacketRect opening = {
    INSERT_LEFT / (float)FRAME_SIZE, INSERT_TOP / (float)FRAME_SIZE,
    (INSERT_LEFT + INSERT_SIZE) / (float)FRAME_SIZE,
    (INSERT_TOP + INSERT_SIZE) / (float)FRAME_SIZE
  };
  // Draw the frame around the insert. Sharing the same projected edges keeps
  // the artwork flush with the case even on Orbit's tilted quads.
  const JacketRect strips[] = {
    {0, 0, 1, opening.top}, {0, opening.bottom, 1, 1},
    {0, opening.top, opening.left, opening.bottom},
    {opening.right, opening.top, 1, opening.bottom}
  };

  GSTEST savedTest = *gsGlobal->Test;
  int alphaEnable = gsGlobal->PrimAlphaEnable;
  int pabe = gsGlobal->PABE;
  uint64_t blend = gsGlobal->PrimAlpha;
  gsGlobal->PrimAlphaEnable = GS_SETTING_ON;
  gsGlobal->Test->ATST = 6; // Greater than zero. Transparent texels own no depth.
  gsGlobal->Test->AREF = 0;
  gsGlobal->Test->AFAIL = 0;
  gsKit_set_test(gsGlobal, GS_ATEST_ON);
  gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
  for (unsigned i = 0; i < sizeof(strips) / sizeof(*strips); i++)
    drawJacketRegion(&frame, corners, strips[i], strips[i], z, color);
  gsKit_set_test(gsGlobal, GS_ATEST_OFF);

  // Preserve the view's opacity while filling the opening with the jacket.
  int bound = bindTextureSafe(gsGlobal, cover);
  if (bound) {
    int opacity = (color >> 24) & 0xff;
    gsKit_set_primalpha(gsGlobal, GS_SETREG_ALPHA(0, 1, 2, 1, opacity), 0);
    drawJacketRegion(cover, corners, opening, (JacketRect){0, 0, 1, 1}, z, color);
  }
  gsKit_set_primalpha(gsGlobal, blend, pabe);
  gsGlobal->PrimAlphaEnable = alphaEnable;
  *gsGlobal->Test = savedTest;
  gsKit_set_test(gsGlobal, savedTest.ATE ? GS_ATEST_ON : GS_ATEST_OFF);
  return bound;
}
