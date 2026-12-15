/* The faces of the profiles (Luma): one of the 148 avatars (assets/avatars/avatar_NNN.jpg). The seed names it: an
   avatar's own seed is FACE_AV(i); an older profile's seed (a character of the drawn faces) maps to one too, and is moved
   to a free avatar of its own once (core/profiles.c). The palette stays in the record (it syncs) but no longer shows. */
#ifndef SB_FACE_H
#define SB_FACE_H
#include <stdint.h>

#define FACE_PALETTES 20
#define FACE_KINDS 148
#define FACE_AV(i) (0xA7000000u | (unsigned)(i))  /* avatar i's seed (0..FACE_KINDS-1) */
int face_is_avatar(unsigned seed);                    /* a seed made by FACE_AV (an older one: no) */
#define FACE_STARTERS FACE_KINDS
extern const unsigned face_starters[FACE_STARTERS];  /* the characters, in the order the grid shows them */

typedef struct { float lookX, lookY; /* -1..1: where the eyes look */ float blink; /* 0 open .. 1 shut */ float squint; /* 0..1 */ float turn; /* -1..1: the head turned inside its disc (a shake: no) */ } FaceLife;

void     face_colors(int pal, uint32_t *ground, uint32_t *figure); /* a palette's colour (0xAARRGGBB); figure: the same */
uint32_t face_glow(unsigned seed, int pal);         /* the colour the page's glows and highlights take for this face */
int      face_kind(unsigned seed);                  /* which character (0..FACE_KINDS-1) */
void     face_tick(float dt);                       /* once a frame: the faces' own clock (breathing, blinking) */
/* a face centred on (cx, cy), d across (layout units); life NULL: it lives by itself (blinks, glances about) */
void     face_draw(unsigned seed, int pal, float cx, float cy, float d, const FaceLife *life, float alpha);
void     face_set_assets(const char *assetDir);    /* where the avatars are (once, at start) */
void     face_cache_clear(void);                    /* (nothing kept: kept for the callers) */
#endif
