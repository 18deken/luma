/* Luma: a game's score card (Home's Scores row, the Scores page): the league, the two teams with their crests and
   scores, and how the game stands (LIVE with its clock, its time and channel, or Final). Drawn at any size: every
   measure is a share of its height. A score just changed pulses in the theme's colour for a few seconds. */
#include "ui/scorecard.h"
#include "ui/gfx.h"
#include "ui/text.h"
#include "ui/img.h"
#include "core/app.h"
#include "core/i18n.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static void logo(const char *url, float x, float y, float s, float a) {
  if (!url || !*url) { gfx_circle(x + s / 2, y + s / 2, s * 0.42f, WHITE_A((int)(30 * a))); return; }
  float asp = 1; GLuint t = img_get(url, 160, 160, &asp); if (!t) { gfx_circle(x + s / 2, y + s / 2, s * 0.42f, WHITE_A((int)(22 * a))); return; }
  float w = s, h = s; if (asp > 1) h = s / asp; else if (asp > 0) w = s * asp; gfx_image(t, x + (s - w) / 2, y + (s - h) / 2, w, h, 0, WHITE_A((int)(255 * a)), 0, 0, 1, 1); }
static float fit_px(const char *t, int px, int weight, float maxW) { float w = text_width(t, px, weight, 0); return w > maxW && w > 0 ? fmaxf(px * 0.62f, px * maxW / w) : (float)px; }
void scorecard_draw(const ScoreCard *c, float x, float y, float w, float h, float focus) {
  float u = h / 300.0f, r = 26 * u, pad = 26 * u; uint32_t bg = RGB(30, 30, 34);
  gfx_rrect(x, y, w, h, r, bg); if (c->state == 1) gfx_rrect_v(x, y, w, h * 0.5f, r, RGBA(216, 50, 60, 26), RGBA(216, 50, 60, 0));
  gfx_ring(x, y, w, h, r, focus > 0.01f ? 3 * u : 1.2f * u, focus > 0.01f ? col_alpha(ACC2 | 0xff000000u, 0.4f + 0.6f * focus) : WHITE_A(24));
  /* the league, and how the game stands */
  float ty = y + pad; logo(c->leagueLogo, x + pad, ty - 2 * u, 34 * u, 0.9f);
  { int px = (int)(22 * u); text_draw(c->league ? c->league : "", x + pad + 44 * u, ty + 17 * u - text_line_height(px) / 2.0f, px, 600, WHITE_A(170), 0, w * 0.5f, ALIGN_LEFT); }
  { char b[80]; uint32_t bc, tc = WHITE_A(255); int px = (int)(21 * u);
    if (c->state == 1) { snprintf(b, sizeof b, "%s%s%s", T("LIVE"), c->detail[0] ? " \xc2\xb7 " : "", c->detail); bc = RGB(0xd8, 0x32, 0x3c); }
    else if (c->state == 2) { snprintf(b, sizeof b, "%s", T("Final")); bc = WHITE_A(30); tc = WHITE_A(200); }
    else { snprintf(b, sizeof b, "%s%s", c->day ? T("Tomorrow") : "", c->day ? " " : ""); size_t L = strlen(b); snprintf(b + L, sizeof b - L, "%s", c->when); bc = col_alpha(ACC | 0xff000000u, 0.22f); tc = ACC3 | 0xff000000u; }
    float bw = text_width(b, px, 800, 0.4f) + 26 * u, bh = 36 * u, bx = x + w - pad - bw; if (bw > w * 0.6f) bw = w * 0.6f, bx = x + w - pad - bw;
    gfx_rrect(bx, ty - 1 * u, bw, bh, bh / 2, bc); if (c->state == 1) { float k = 0.5f + 0.5f * sinf((float)app_now() * 4); gfx_circle(bx + 13 * u, ty - 1 * u + bh / 2, 4 * u, WHITE_A((int)(140 + 115 * k))); }
    text_draw(b, bx + (c->state == 1 ? 22 * u : 13 * u), ty - 1 * u + bh / 2 - text_line_height(px) / 2.0f, px, 800, tc, 0.4f, bw - 26 * u, ALIGN_LEFT); }
  float pulse = c->changedAt > 0 ? (float)(1 - (app_now() - c->changedAt) / 4.0) : 0; if (pulse < 0) pulse = 0;
  if (c->teams) { /* the two teams: away above, home below (as ESPN shows them) */
    int sA = atoi(c->sa), sH = atoi(c->sh), over = c->state == 2; float rowH = 82 * u, y0 = y + 86 * u;
    for (int k = 0; k < 2; k++) { const char *nm = k ? c->home : c->away, *lg = k ? c->homeLogo : c->awayLogo, *sc = k ? c->sh : c->sa; int lost = over && (k ? sH < sA : sA < sH);
      float ry = y0 + k * rowH, a = lost ? 0.55f : 1; logo(lg, x + pad, ry + 8 * u, 62 * u, a);
      float scW = 0; int spx = (int)(52 * u); if (c->state && *sc) { scW = text_width(sc, spx, 800, 0) + 6 * u; float sk = 1 + 0.18f * pulse * (float)fabs(sinf(pulse * 9)); uint32_t scc = col_alpha(pulse > 0 ? (ACC3 | 0xff000000u) : WHITE_A(255), a);
        gfx_scale_push(sk, sk, x + w - pad - scW / 2, ry + rowH / 2); text_draw(sc, x + w - pad, ry + rowH / 2 - text_line_height(spx) / 2.0f, spx, 800, scc, 0, 0, ALIGN_RIGHT); gfx_scale_pop(); }
      float nx = x + pad + 78 * u, nw = w - (nx - x) - pad - scW - 10 * u; float px = fit_px(nm, (int)(32 * u), 700, nw);
      text_draw(nm, nx, ry + rowH / 2 - text_line_height((int)px) / 2.0f, (int)px, 700, WHITE_A((int)(255 * a)), 0, nw, ALIGN_LEFT); } }
  else { /* a fight night, a race: its name */
    int px = (int)(34 * u); text_draw(c->title, x + pad, y + 100 * u, px, 800, WHITE_A(255), 0, w - 2 * pad, ALIGN_LEFT);
    if (c->state == 1 && c->detail[0]) text_draw(c->detail, x + pad, y + 100 * u + text_line_height(px) + 8 * u, (int)(24 * u), 600, WHITE_A(170), 0, w - 2 * pad, ALIGN_LEFT); }
  /* under it: the channel that carries it (before it starts) */
  if (c->state == 0 && c->tv[0]) { int px = (int)(20 * u); char t[64]; snprintf(t, sizeof t, "%s", c->tv); text_draw(t, x + pad, y + h - pad - text_line_height(px), px, 600, WHITE_A(130), 0.3f, w - 2 * pad, ALIGN_LEFT); } }
void scorecard_more(float x, float y, float w, float h, int n, float focus) {
  float u = h / 300.0f, r = 26 * u; gfx_rrect(x, y, w, h, r, RGB(30, 30, 34)); gfx_ring(x, y, w, h, r, focus > 0.01f ? 3 * u : 1.2f * u, focus > 0.01f ? col_alpha(ACC2 | 0xff000000u, 0.4f + 0.6f * focus) : WHITE_A(24));
  int px = (int)(36 * u); text_draw(T("See all"), x + w / 2, y + h / 2 - text_line_height(px) - 4 * u, px, 800, WHITE_A(255), 0, w - 40 * u, ALIGN_CENTER);
  char t[48]; snprintf(t, sizeof t, "%d %s", n, T("games today")); text_draw(t, x + w / 2, y + h / 2 + 8 * u, (int)(24 * u), 600, WHITE_A(150), 0, w - 40 * u, ALIGN_CENTER); }
