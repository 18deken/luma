/* Luma: Scores on the phone. Home's Scores row (today's games as score cards, live first, See all last) and the
   Scores page (SCR_SCORES): its filters (All, Live, Today, Tomorrow, each league) over a grid of cards, two across on a
   phone, more on a tablet. A card tapped: where the game is on (core/sports.c), as a channel plays. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "phone/phone.h"
#include "core/keys.h"
#include "core/i18n.h"
#include "core/sports.h"
#include "core/live.h"
#include "core/hit.h"
#include "ui/text.h"
#include "ui/scorecard.h"
#define DK RGB(10, 9, 15)

/* ================= Home's row ================= */
static ItemList row; static unsigned rowGen = ~0u;
static void row_fresh(void) { if (rowGen == sports_list_gen() && row.items) return; rowGen = sports_list_gen(); itemlist_clear(&row); sports_items(&row, 40); }
const Item *ph_scores_item(int i) { row_fresh(); return i >= 0 && i < row.n ? &row.items[i] : NULL; }
float ph_scores_row(float y, Scroll *s, int rowIdx, HitFn focus, int focusedIdx) {
  row_fresh(); static float open; open += ((row.n > 1 ? 1.f : 0.f) - open) * clampf(phDt * 7, 0, 1); if (open < 0.002f) { open = 0; scroll_tick(s); return 0; } if (open > 0.998f) open = 1;
  float cw = fminf(SB_W - 2 * PAD - 80, 620), ch = cw * 0.56f, gap = 20, top = 52, h0 = top + ch + 36, ok = open * open * (3 - 2 * open), h = h0 * ok;
  if (y + h < -10 || y > SB_H + 10) { scroll_tick(s); return h; }
  sports_scores_seen(); /* (on the screen: the scores every 30 s) */
  gfx_opacity_push(ok); ph_row_name(T("Scores"), y, F_H2 - 2, top);
  s->max = row.n * (cw + gap) - gap + 2 * PAD - SB_W; if (s->max < 0) s->max = 0; scroll_tick(s); ph_drag(0, y + top, SB_W, ch, s, 0);
  int rtl = app_rtl();
  for (int i = 0; i < row.n; i++) { const Item *it = &row.items[i]; float x = PAD + i * (cw + gap) - s->pos; if (rtl) x = SB_W - x - cw; if (x > SB_W || x + cw < 0) continue;
    float pk = press_k(x, y + top, cw, ch), sc = 1 - 0.04f * pk; gfx_scale_push(sc, sc, x + cw / 2, y + top + ch / 2);
    ScoreCard c; if (!strcmp(it->id, SCORES_ALL_ID)) scorecard_more(x, y + top, cw, ch, sports_today_count(), focusedIdx == i); else if (sports_card(it->id, &c)) scorecard_draw(&c, x, y + top, cw, ch, focusedIdx == i);
    gfx_scale_pop(); hit_add(x, y + top, cw, ch, focus, NULL, rowIdx, i); }
  gfx_opacity_pop(); return h; }

/* ================= the Scores page ================= */
#define MAXF 24
static struct { int f, nf, fv[MAXF], n; char fl[MAXF][48]; ScoreCard c[300]; Scroll v, fs; unsigned gen; double openAt; float fx[MAXF], fw[MAXF]; } S;
static void filters(void) { ScoreCard t[1]; static const char *const B[4] = { "All", "Live", "Today", "Tomorrow" }; int keep = S.f < S.nf ? S.fv[S.f] : 0; S.nf = 0;
  for (int i = 0; i < 4; i++) { if ((i == 1 || i == 3) && !sports_cards(i, t, 1)) continue; snprintf(S.fl[S.nf], 48, "%s", T(B[i])); S.fv[S.nf++] = i; }
  for (int l = 0; l < sports_leagues() && S.nf < MAXF; l++) if (sports_cards(10 + l, t, 1)) { snprintf(S.fl[S.nf], 48, "%s", sports_league_name(l)); S.fv[S.nf++] = 10 + l; }
  S.f = 0; for (int i = 0; i < S.nf; i++) if (S.fv[i] == keep) S.f = i; }
static void load(void) { filters(); S.n = sports_cards(S.nf ? S.fv[S.f] : 0, S.c, 300); S.gen = sports_gen(); }
static void pick(int i, int b) { (void)b; if (i < 0 || i >= S.nf || i == S.f) return; S.f = i; S.n = sports_cards(S.fv[i], S.c, 300); S.v.pos = 0; S.v.vel = 0; pplat_haptic_k(HK_TICK, 0.4f); }
static void watch(int i, int b) { (void)b; if (i < 0 || i >= S.n) return; const ScoreCard *c = &S.c[i]; Item it; memset(&it, 0, sizeof it);
  snprintf(it.id, sizeof it.id, "%s", c->id); snprintf(it.type, sizeof it.type, "tv"); snprintf(it.name, sizeof it.name, "%s", c->title);
  snprintf(it.logo, sizeof it.logo, "%s", c->homeLogo[0] ? c->homeLogo : c->leagueLogo ? c->leagueLogo : ""); snprintf(it.poster, sizeof it.poster, "%s", it.logo);
  live_start(&it, NULL, 0, 0); }
static void sc_enter(const void *p) { (void)p; extern int app_entered_by_swipe; if (app_entered_by_swipe && S.gen) return; S.f = 0; S.nf = 0; load(); S.v.pos = S.v.vel = 0; S.fs.pos = S.fs.vel = 0; S.openAt = app_now();
  fprintf(stderr, "[scores] page: %d games, %d filters\n", S.n, S.nf); }
static void sc_draw(void) {
  if (S.gen != sports_gen()) { int f = S.fv[S.f]; load(); (void)f; }
  sports_scores_seen();
  ph_drag(0, 0, SB_W, SB_H - INS_B - BAR_H, &S.v, 1); scroll_tick(&S.v);
  gfx_rect(0, 0, SB_W, SB_H, DK); float L = PAD, W = SB_W - 2 * PAD; if (W > 1800) { L = (SB_W - 1800) / 2; W = 1800; }
  float k = clampf((float)((app_now() - S.openAt) / 0.35), 0, 1); k = 1 - (1 - k) * (1 - k) * (1 - k);
  float top = INS_T + 26, sc = S.v.pos, ty = top - sc;
  gfx_opacity_push(k);
  text_draw(T("Scores"), L, ty, F_H1 + 8, 800, WHITE_A(255), -0.8f, W, ALIGN_START);
  /* the grid */
  int cols = W >= 1500 ? 4 : W >= 1000 ? 3 : 2; float gap = 16, cw = (W - gap * (cols - 1)) / cols, ch = cw * (cols == 2 ? 0.78f : 0.58f);
  float fy0 = ty + text_line_height(F_H1 + 8) + 18, fyS = INS_T + 10, fy = fy0 > fyS ? fy0 : fyS, ph = 58, gy = fy0 + ph + 24;
  gfx_clip_push(0, fy + ph + 8, SB_W, SB_H);
  if (!S.n) text_draw(T("No games today"), SB_W / 2, gy + 80, F_SMALL + 4, 600, TXT2, 0, W, ALIGN_CENTER);
  for (int i = 0; i < S.n; i++) { float x = L + (i % cols) * (cw + gap), y = gy + (i / cols) * (ch + gap); if (y > SB_H || y + ch < fy) continue;
    float pk = press_k(x, y, cw, ch), s = 1 - 0.04f * pk; gfx_scale_push(s, s, x + cw / 2, y + ch / 2); scorecard_draw(&S.c[i], x, y, cw, ch, 0); gfx_scale_pop();
    if (y + ch > fy + ph + 8) hit_act(x, y < fy + ph + 8 ? fy + ph + 8 : y, cw, y < fy + ph + 8 ? ch - (fy + ph + 8 - y) : ch, watch, i, 0); }
  gfx_clip_pop();
  /* the filters (they stay at the top once there) */
  if (fy0 < fyS) { gfx_rect(0, 0, SB_W, fy + ph + 8, col_alpha(DK, 0.97f)); gfx_rrect_v(0, fy + ph + 8, SB_W, 22, 0, col_alpha(DK, 0.97f), col_alpha(DK, 0)); }
  { float tot = 0; for (int i = 0; i < S.nf; i++) { S.fw[i] = text_width(S.fl[i], F_SMALL + 1, 700, 0) + 40; S.fx[i] = tot; tot += S.fw[i] + 10; }
    S.fs.max = tot - 10 - W; if (S.fs.max < 0) S.fs.max = 0; scroll_tick(&S.fs); ph_drag(0, fy, SB_W, ph, &S.fs, 0); int rtl = app_rtl();
    for (int i = 0; i < S.nf; i++) { float x = L + S.fx[i] - S.fs.pos, w = S.fw[i]; if (rtl) x = SB_W - x - w; if (x > SB_W || x + w < 0) continue; int on = i == S.f;
      gfx_rrect(x, fy, w, ph, ph / 2, on ? (ACC | 0xff000000u) : WHITE_A(press_k(x, fy, w, ph) > 0 ? 34 : 16));
      text_draw(S.fl[i], x + w / 2, fy + ph / 2 - text_line_height(F_SMALL + 1) / 2.0f, F_SMALL + 1, 700, on ? RGB(0x14, 0x10, 0x08) : WHITE_A(220), 0, 0, ALIGN_CENTER); hit_act(x, fy, w, ph, pick, i, 0); } }
  gfx_opacity_pop();
  { float bottom = gy + sc + ((S.n + cols - 1) / cols) * (ch + gap) + 40; S.v.max = bottom - (SB_H - INS_B - BAR_H); if (S.v.max < 0) S.v.max = 0; } }
static int sc_key(int k) { if (k == K_CH_UP) { scroll_top(&S.v); return 1; } return 0; }
static void sc_out(float k) { phone_out(sc_draw, k); }
Screen phScores = { sc_enter, NULL, sc_key, NULL, sc_draw, NULL, NULL, NULL, NULL, sc_out };
void scores_open(void) { app_go(SCR_SCORES, NULL, 0); }
