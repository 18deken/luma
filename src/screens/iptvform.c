/* Luma: adding an IPTV list on the TV itself (Settings > IPTV lists): an M3U link or an Xtream Codes account, typed
   with the remote (the TV's keyboard, or the system's where the TV has one). Over Settings; Back closes it. */
#include "screens/iptvform.h"
#include "core/iptv.h"
#include "core/keys.h"
#include "core/i18n.h"
#include "core/app.h"
#include "ui/gfx.h"
#include "ui/text.h"
#include "ui/widgets.h"
#include "ui/osk.h"
#include "platform/plat.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <string.h>

static struct { int kind, zone, editing, open; char f[4][1024]; char err[160]; Osk osk; Tween in; Nudge nudge; } F;
/* the fields: 0 name, 1 address, 2 guide (M3U) or username (Xtream), 3 password (Xtream) */
static int nfields(void) { return F.kind ? 4 : 3; }
static size_t fcap(int i) { return i == 0 ? 64 : i >= 2 && F.kind ? 128 : 1024; }
static const char *hint(int i) { switch (i) { case 0: return T("Name (optional)"); case 1: return F.kind ? T("Server (http://host:port)") : T("List address (http://\xe2\x80\xa6)"); case 2: return F.kind ? T("Username") : T("Guide address (XMLTV, optional)"); default: return T("Password"); } }
static void stop_typing(void) { if (F.editing) { F.editing = 0; SDL_StopTextInput(); osk_close(&F.osk); } }
static void close_form(void) { stop_typing(); F.open = 0; tween_to(&F.in, 0, 0.22f, EASE_CSS_EASE); }
static void add(void) {
  const char *u = F.f[1]; while (*u == ' ') u++;
  if (!*u) { snprintf(F.err, sizeof F.err, "%s", F.kind ? T("Enter the server address") : T("Enter the list address")); F.zone = 1; return; }
  if (F.kind && (!F.f[2][0] || !F.f[3][0])) { snprintf(F.err, sizeof F.err, "%s", T("Enter the username and password")); F.zone = F.f[2][0] ? 3 : 2; return; }
  if (!iptv_add(F.kind ? "xtream" : "m3u", F.f[0], u, F.kind ? F.f[2] : "", F.kind ? F.f[3] : "", F.kind ? "" : F.f[2])) { snprintf(F.err, sizeof F.err, "%s", T("Check the details and try again.")); return; }
  toast(T("Added. Its channels arrive in a moment."), 2600, NULL); close_form(); }
static int key(int k) {
  if (!F.open) { app_overlay = NULL; return -1; }
  int nf = nfields();
  if (F.editing && F.osk.open) { int r = osk_key(&F.osk, k, F.f[F.zone], fcap(F.zone)); if (r) F.err[0] = 0;
    if (r == 2) { stop_typing(); F.zone = F.zone + 1 <= nf ? F.zone + 1 : nf; } else if (!r && k == K_UP) stop_typing(); else if (!r && k == K_BACK) stop_typing(); return 1; }
  if (F.editing) { char *f = F.f[F.zone];
    if (k == K_BACK) { size_t n = strlen(f); if (n) { n--; while (n && (f[n] & 0xc0) == 0x80) n--; f[n] = 0; } else stop_typing(); return 1; }
    if (k == K_OK || k == K_DOWN) { stop_typing(); F.zone = F.zone + 1 <= nf ? F.zone + 1 : nf; return 1; }
    if (k == K_UP) { stop_typing(); return 1; } return 1; }
  if (k == K_BACK) { close_form(); return 1; }
  if (k == K_DOWN) { if (F.zone < nf) F.zone++; else nudge_start(&F.nudge, k); }
  else if (k == K_UP) { if (F.zone > 0) F.zone--; else nudge_start(&F.nudge, k); }
  else if (k == K_LEFT || k == K_RIGHT) nudge_start(&F.nudge, k);
  else if (k == K_OK) { if (F.zone < nf) { F.editing = 1; F.err[0] = 0; if (plat_text_input()) SDL_StartTextInput(); else osk_open(&F.osk); } else add(); }
  return 1; }
static void text(const char *s) { if (!F.editing) return; char *f = F.f[F.zone]; size_t cap = fcap(F.zone);
  if (!strcmp(s, "\b")) { size_t n = strlen(f); while (n && ((unsigned char)f[n - 1] & 0xc0) == 0x80) n--; if (n) n--; f[n] = 0; return; }
  if ((unsigned char)s[0] < 0x20) return; if (strlen(f) + strlen(s) < cap) strcat(f, s); F.err[0] = 0; }
static void tick(float dt) { tween_tick(&F.in, dt); osk_tick(&F.osk, dt); nudge_tick(&F.nudge, dt); if (!F.open && F.in.v <= 0.001f && app_overlay == &iptvForm) app_overlay = NULL; }
static void draw(void) {
  float a = F.in.v; if (a <= 0.001f) return; int nf = nfields();
  gfx_rect(0, 0, SB_W, SB_H, BLACK_A((int)(170 * a)));
  gfx_opacity_push(a);
  float W = 980, lh = text_line_height(28), fh = 18 * 2 + lh, bh = 16 * 2 + text_line_height(29);
  float H = 60 + text_line_height(40) + 14 + text_line_height(24) + 30 + nf * (fh + 16) + 14 + bh + (F.err[0] ? 16 + text_line_height(24) : 0) + 50;
  float x = SB_W / 2 - W / 2, y = SB_H / 2 - H / 2 - F.osk.a.v * (osk_height() + 30) / 2; if (y < 30) y = 30;
  gfx_offset_push(0, 24 * (1 - a));
  gfx_rrect(x, y, W, H, 36, RGB(0x1c, 0x1c, 0x20)); gfx_ring(x, y, W, H, 36, 1.2f, WHITE_A(26));
  float cx = x + 60, cw = W - 120, yy = y + 50;
  text_draw(F.kind ? T("Add an Xtream Codes account") : T("Add an M3U list"), cx, yy, 40, 700, WHITE_A(255), 0, cw, ALIGN_LEFT); yy += text_line_height(40) + 14;
  text_draw(F.kind ? T("Its live channels in Live TV; its films and series as sources of the titles you open") : T("Its channels show up in Live TV"), cx, yy, 24, 400, WHITE_A(170), 0, cw, ALIGN_LEFT); yy += text_line_height(24) + 30;
  for (int i = 0; i < nf; i++) { int foc = F.zone == i; float nx = foc ? nudge_x(&F.nudge) : 0, ny = foc ? nudge_y(&F.nudge) : 0;
    gfx_rrect(cx + nx, yy + ny, cw, fh, fh / 2, foc ? col_alpha(ACC | 0xff000000u, 0.30f) : WHITE_A(18)); if (foc) gfx_ring(cx + nx, yy + ny, cw, fh, fh / 2, 2, ACC2 | 0xff000000u);
    const char *v = F.f[i]; char shown[1100];
    if (F.kind && i == 3) { size_t n = 0; for (const char *p = v; *p && n < 300; p++) if ((*p & 0xc0) != 0x80) { memcpy(shown + n * 3, "\xe2\x80\xa2", 3); n++; } shown[n * 3] = 0; } else snprintf(shown, sizeof shown, "%s", v);
    float tw = text_width(shown, 28, 400, 0), room = cw - 60, off = tw > room ? tw - room : 0;
    gfx_clip_push(cx + 30, yy, room + 4, fh);
    if (shown[0]) text_draw(shown, cx + 30 - off + nx, yy + 18 + ny, 28, 400, WHITE_A(255), 0, 0, ALIGN_LEFT); else text_draw(hint(i), cx + 30 + nx, yy + 18 + ny, 28, 400, WHITE_A(120), 0, room, ALIGN_LEFT);
    if (foc && F.editing && ((int)(app_now() * 2) & 1)) gfx_rect(cx + 30 + (shown[0] ? tw - off + 2 : 0) + nx, yy + 20 + ny, 3, lh - 4, WHITE_A(255));
    gfx_clip_pop(); yy += fh + 16; }
  yy += 14;
  { int foc = F.zone == nf; const char *lb = T("Add"); float bw = text_width(lb, 29, 700, 0.2f) + 120, bx = cx; float nx = foc ? nudge_x(&F.nudge) : 0, ny = foc ? nudge_y(&F.nudge) : 0;
    gfx_rrect(bx + nx, yy + ny, bw, bh, bh / 2, foc ? (ACC | 0xff000000u) : WHITE_A(30)); text_draw(lb, bx + bw / 2 + nx, yy + 16 + ny, 29, 700, foc ? RGB(0x1a, 0x14, 0x05) : WHITE_A(230), 0.2f, 0, ALIGN_CENTER);
    text_draw(T("Back to close"), cx + cw, yy + bh / 2 - text_line_height(22) / 2.0f, 22, 500, WHITE_A(120), 0, 0, ALIGN_RIGHT); yy += bh; }
  if (F.err[0]) { yy += 16; text_draw(F.err, cx, yy, 24, 500, RGB(0xff, 0x9a, 0x9a), 0, cw, ALIGN_LEFT); }
  gfx_offset_pop();
  if (F.osk.a.v > 0.001f) { float kw = 10 * 76 + 9 * 8; osk_draw(&F.osk, SB_W / 2 - kw / 2, y + H + 30, kw); }
  gfx_opacity_pop(); }
Screen iptvForm = { NULL, NULL, key, tick, draw, NULL, NULL, text, NULL, NULL };
void iptvform_open(int xtream) { memset(F.f, 0, sizeof F.f); F.err[0] = 0; F.kind = xtream ? 1 : 0; F.zone = 1; F.editing = 0; F.open = 1; memset(&F.osk, 0, sizeof F.osk); tween_set(&F.in, 0); tween_to(&F.in, 1, 0.26f, EASE_OUT); app_overlay = &iptvForm; }
