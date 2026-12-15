/* The faces of the profiles (see face.h): Luma's avatars, pictures shipped in the app (assets/avatars), decoded once
   at one size and drawn round at any size, breathing a little (they are not stills on a page). */
#include "ui/face.h"
#include "ui/gfx.h"
#include "ui/img.h"
#include "ui/avatars.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static const uint32_t PAL[FACE_PALETTES] = { /* (the old disc colours: kept in the records, and for whatever still asks) */
  0xffF3E6D0, 0xffF6B89A, 0xffE7B3B0, 0xffCDBDEB, 0xff9CCFF2, 0xff8FD9B6, 0xffF5D77A, 0xff4B3A86, 0xff1E4D4F, 0xff3E5A3A,
  0xff3C5A80, 0xff44475A, 0xffFF8A80, 0xffFFB74D, 0xffDCE775, 0xff4DD0E1, 0xff7986CB, 0xffF48FB1, 0xffA1887F, 0xff2B2B3A,
};
#define S8(n) FACE_AV(n), FACE_AV(n + 1), FACE_AV(n + 2), FACE_AV(n + 3), FACE_AV(n + 4), FACE_AV(n + 5), FACE_AV(n + 6), FACE_AV(n + 7)
const unsigned face_starters[FACE_STARTERS] = { S8(0), S8(8), S8(16), S8(24), S8(32), S8(40), S8(48), S8(56), S8(64), S8(72), S8(80), S8(88), S8(96),
  S8(104), S8(112), S8(120), S8(128), S8(136), FACE_AV(144), FACE_AV(145), FACE_AV(146), FACE_AV(147) };
#if AV_N != FACE_KINDS
#error "avatars.h and face.h disagree on how many avatars"
#endif
int face_is_avatar(unsigned seed) { return (seed & 0xff000000u) == 0xA7000000u && (seed & 0xffffffu) < FACE_KINDS; }
void face_colors(int pal, uint32_t *g, uint32_t *f) { pal = ((pal % FACE_PALETTES) + FACE_PALETTES) % FACE_PALETTES; if (g) *g = PAL[pal]; if (f) *f = PAL[pal]; }
int face_kind(unsigned seed) { if (face_is_avatar(seed)) return (int)(seed & 0xffffffu); return (int)((seed * 2654435761u) >> 8) % FACE_KINDS; } /* (an older seed: one avatar, the same everywhere) */
uint32_t face_glow(unsigned seed, int pal) { (void)pal; return AV_COL[face_kind(seed)]; }
void face_cache_clear(void) {}
static double T; /* the faces' clock */
void face_tick(float dt) { T += dt > 0.1f ? 0.1f : dt; }
static char base[1024];
void face_set_assets(const char *dir) { snprintf(base, sizeof base, "%s", dir ? dir : ""); }
#define PX 192 /* the size every avatar is decoded at: one texture each, whatever size it is drawn */
void face_draw(unsigned seed, int pal, float cx, float cy, float d, const FaceLife *life, float alpha) {
  (void)pal; if (alpha <= 0.002f || d <= 1) return;
  int k = face_kind(seed); float ph = (float)(k * 1.37 + fmod(cx * 0.013 + cy * 0.007, 6.28)); /* (each face its own moment) */
  float br = 1 + 0.012f * sinf((float)T * 1.6f + ph); /* (breathing) */
  if (life) br *= 1 - 0.03f * life->squint;
  float R = d / 2 * br, x = cx + (life ? life->turn * 0.04f * d : 0);
  char u[1200]; snprintf(u, sizeof u, "file://%s/avatars/avatar_%03d.jpg", base, k + 1); float asp;
  GLuint t = img_get(u, PX, PX, &asp); unsigned a = (unsigned)(alpha * 255 + 0.5f);
  if (!t) { gfx_circle(cx, cy, d / 2, col_alpha(AV_COL[k] | 0xff000000u, 0.35f * alpha)); return; } /* (the moment it loads: its colour) */
  gfx_image(t, x - R, cy - R, 2 * R, 2 * R, R, (a << 24) | 0xffffffu, 0, 0, 1, 1);
}
