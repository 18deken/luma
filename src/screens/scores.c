/* Luma: the Scores page (Home's Scores row > See all): the games as score cards, four across, under their filters
   (All, Live, Today, Tomorrow, each league). OK on a game: where it is on (core/sports.c), as a channel starts. Over
   Home; Back closes it (from the cards: first up to the filters). */
#include "core/sports.h"
#include "core/live.h"
#include "core/keys.h"
#include "core/i18n.h"
#include "core/app.h"
#include "ui/gfx.h"
#include "ui/text.h"
#include "ui/widgets.h"
#include "ui/scorecard.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

#define COLS 4
#define MAXF 24
extern Screen scoresPage;
static struct { int open, zone, f, idx, nf, fv[MAXF]; char fl[MAXF][48]; ScoreCard *c; int n; Tween in, scroll; unsigned gen; double at; } P;
static void filters(void) { P.nf = 0;
  static const char *const BASE[4] = { "All", "Live", "Today", "Tomorrow" }; ScoreCard tmp[1];
  for (int i = 0; i < 4; i++) { if (i == 1 && !sports_cards(1, tmp, 1)) continue; if (i == 3 && !sports_cards(3, tmp, 1)) continue; snprintf(P.fl[P.nf], 48, "%s", T(BASE[i])); P.fv[P.nf++] = i; }
  for (int l = 0; l < sports_leagues() && P.nf < MAXF; l++) if (sports_cards(10 + l, tmp, 1)) { snprintf(P.fl[P.nf], 48, "%s", sports_league_name(l)); P.fv[P.nf++] = 10 + l; } }
static void load(void) { static ScoreCard buf[300]; P.c = buf; char keep[64] = ""; if (P.idx < P.n) snprintf(keep, sizeof keep, "%s", P.c[P.idx].id);
  int fv = P.f < P.nf ? P.fv[P.f] : 0; filters(); P.f = 0; for (int i = 0; i < P.nf; i++) if (P.fv[i] == fv) P.f = i;
  P.n = sports_cards(P.nf ? P.fv[P.f] : 0, buf, 300); P.idx = 0; for (int i = 0; i < P.n; i++) if (keep[0] && !strcmp(P.c[i].id, keep)) P.idx = i; P.gen = sports_gen(); }
static void close_page(void) { P.open = 0; tween_to(&P.in, 0, 0.22f, EASE_CSS_EASE); }
static void watch(void) { if (P.idx >= P.n) return; const ScoreCard *c = &P.c[P.idx]; Item it; memset(&it, 0, sizeof it); snprintf(it.id, sizeof it.id, "%s", c->id); snprintf(it.type, sizeof it.type, "tv");
  snprintf(it.name, sizeof it.name, "%s", c->title); snprintf(it.logo, sizeof it.logo, "%s", c->homeLogo[0] ? c->homeLogo : c->leagueLogo ? c->leagueLogo : ""); snprintf(it.poster, sizeof it.poster, "%s", it.logo);
  close_page(); live_start(&it, NULL, 0, 0); }
static int key(int k) {
  if (!P.open) { app_overlay = NULL; return -1; }
  if (k == K_BACK) { if (P.zone == 1) { P.zone = 0; return 1; } close_page(); return 1; }
  if (P.zone == 0) {
    if (k == K_LEFT || k == K_RIGHT) { int d = app_mirror_key(k) == K_RIGHT ? 1 : -1; if (P.f + d >= 0 && P.f + d < P.nf) { P.f += d; P.n = sports_cards(P.fv[P.f], P.c, 300); P.idx = 0; tween_set(&P.scroll, 0); } return 1; }
    if ((k == K_DOWN || k == K_OK) && P.n) P.zone = 1; return 1; }
  if (k == K_RIGHT) { if (P.idx % COLS < COLS - 1 && P.idx + 1 < P.n) P.idx++; }
  else if (k == K_LEFT) { if (P.idx % COLS) P.idx--; }
  else if (k == K_DOWN) { if (P.idx + COLS < P.n) P.idx += COLS; else if (P.idx / COLS < (P.n - 1) / COLS) P.idx = P.n - 1; }
  else if (k == K_UP) { if (P.idx >= COLS) P.idx -= COLS; else P.zone = 0; }
  else if (k == K_OK) watch();
  return 1; }
static void tick(float dt) { tween_tick(&P.in, dt); tween_tick(&P.scroll, dt); if (!P.open && P.in.v <= 0.001f && app_overlay == &scoresPage) app_overlay = NULL;
  if (P.open && P.gen != sports_gen()) load(); }
static void draw(void) {
  float a = P.in.v; if (a <= 0.001f) return; gfx_rect(0, 0, SB_W, SB_H, RGBA(14, 14, 16, (int)(250 * a))); gfx_opacity_push(a); sports_scores_seen();
  text_draw(T("Scores"), 96, 60, 52, 800, WHITE_A(255), -0.5f, 0, ALIGN_LEFT);
  /* the filters */
  { float x = 96, y = 150, h = 52; for (int i = 0; i < P.nf; i++) { float w = text_width(P.fl[i], 24, 700, 0) + 44; int on = i == P.f, fz = on && P.zone == 0;
      gfx_rrect(x, y, w, h, h / 2, fz ? (ACC | 0xff000000u) : on ? WHITE_A(40) : WHITE_A(14)); text_draw(P.fl[i], x + w / 2, y + h / 2 - text_line_height(24) / 2.0f, 24, 700, fz ? ACC_FG : on ? WHITE_A(255) : WHITE_A(170), 0, 0, ALIGN_CENTER); x += w + 12; } }
  /* the cards */
  float gx = 96, gy = 240, gw = SB_W - 192, gap = 28, cw = (gw - gap * (COLS - 1)) / COLS, ch = cw * 0.56f;
  int row = P.idx / COLS; float want = row * (ch + gap) - (SB_H - gy - ch) * 0.35f; if (want < 0 || P.zone == 0) want = 0; if (fabsf(P.scroll.to - want) > 1) tween_to(&P.scroll, want, 0.3f, EASE_OUT);
  gfx_clip_push(0, gy - 20, SB_W, SB_H - gy + 20);
  if (!P.n) text_draw(T("No games today"), SB_W / 2, gy + 120, 30, 600, WHITE_A(150), 0, 0, ALIGN_CENTER);
  for (int i = 0; i < P.n; i++) { float x = gx + (i % COLS) * (cw + gap), y = gy + (i / COLS) * (ch + gap) - P.scroll.v; if (y > SB_H || y + ch < gy - 20) continue;
    int foc = P.zone == 1 && i == P.idx; if (foc) { gfx_scale_push(1.04f, 1.04f, x + cw / 2, y + ch / 2); } scorecard_draw(&P.c[i], x, y, cw, ch, foc ? 1 : 0); if (foc) gfx_scale_pop(); }
  gfx_clip_pop(); gfx_opacity_pop(); }
Screen scoresPage = { NULL, NULL, key, tick, draw, NULL, NULL, NULL, NULL, NULL };
void scores_open(void) { memset(&P.fv, 0, sizeof P.fv); P.f = 0; P.zone = 0; P.n = 0; P.idx = 0; load(); P.open = 1; tween_set(&P.in, 0); tween_to(&P.in, 1, 0.26f, EASE_OUT); tween_set(&P.scroll, 0); app_overlay = &scoresPage;
  fprintf(stderr, "[scores] open: %d games, %d filters\n", P.n, P.nf); }
