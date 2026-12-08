/* IPTV (Luma): M3U / M3U8 lists and Xtream Codes accounts as live channels (see iptv.h) */
#include "core/iptv.h"
#include "core/app.h"
#include "core/json.h"
#include "core/net.h"
#include "core/store.h"
#include <SDL2/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#define MAXSRC 12
#define MAXCHT 40000              /* channels kept over every source (a big Xtream account has 20 000 and more) */
#define EVERY (6 * 3600.0)        /* fetched again after this long */
#define STORE_KEY "iptvSources"   /* on this device only (the root's tree, never a profile's) */

typedef struct { char id[12], kind[8], name[64], url[1024], user[128], pass[128]; int on, n, err, busy; } Src;
/* err: 0 fine, 1 no answer (network), 2 the server said no (HTTP), 3 no channels in it, 4 the account was refused */
typedef struct { char title[96]; LiveCh *ch; char **url; int n, cap; } Grp;
typedef struct { Grp *g; int ng, cap, total; } Set;

static pthread_mutex_t SM = PTHREAD_MUTEX_INITIALIZER;
static Src S[MAXSRC]; static int nS, loaded, dirty, want, running, pendReady; static Set cur, pend; static unsigned gen = 1; static double lastAt = -1e9;

static unsigned fnv(const char *s, unsigned h) { for (; s && *s; s++) h = (h ^ (unsigned char)*s) * 16777619u; return h; }
static void copy(char *d, size_t cap, const char *s) { snprintf(d, cap, "%s", s ? s : ""); }
static void set_free(Set *s) {
  for (int i = 0; i < s->ng; i++) { for (int k = 0; k < s->g[i].n; k++) free(s->g[i].url[k]); free(s->g[i].url); free(s->g[i].ch); }
  free(s->g); memset(s, 0, sizeof *s); }
static int grp_of(Set *s, const char *title, int *last) {
  if (*last >= 0 && *last < s->ng && !strcmp(s->g[*last].title, title)) return *last;
  for (int i = 0; i < s->ng; i++) if (!strcmp(s->g[i].title, title)) return *last = i;
  if (s->ng == s->cap) { int nc = s->cap ? s->cap * 2 : 32; Grp *g = realloc(s->g, sizeof(Grp) * (size_t)nc); if (!g) return -1; s->g = g; s->cap = nc; }
  Grp *g = &s->g[s->ng]; memset(g, 0, sizeof *g); copy(g->title, sizeof g->title, title); return *last = s->ng++; }
static int add_ch(Set *s, int *last, const char *group, const char *id, const char *name, const char *logo, const char *url) {
  if (s->total >= MAXCHT || !url || !*url || !name) return 0;
  int gi = grp_of(s, group && *group ? group : "Other", last); if (gi < 0) return 0; Grp *g = &s->g[gi];
  if (g->n == g->cap) { int nc = g->cap ? g->cap * 2 : 64; LiveCh *c = realloc(g->ch, sizeof(LiveCh) * (size_t)nc); if (!c) return 0; g->ch = c;
    char **u = realloc(g->url, sizeof(char *) * (size_t)nc); if (!u) return 0; g->url = u; g->cap = nc; }
  LiveCh *c = &g->ch[g->n]; memset(c, 0, sizeof *c);
  copy(c->id, sizeof c->id, id); copy(c->type, sizeof c->type, "tv"); copy(c->name, sizeof c->name, *name ? name : "?");
  if (logo && (!strncmp(logo, "http://", 7) || !strncmp(logo, "https://", 8)) && strlen(logo) < sizeof c->logo) { copy(c->logo, sizeof c->logo, logo); copy(c->poster, sizeof c->poster, logo); }
  g->url[g->n] = strdup(url); if (!g->url[g->n]) return 0; g->n++; s->total++; return 1; }
static void group_title(char *out, size_t cap, const Src *src, const char *group, int multi) {
  if (multi) snprintf(out, cap, "%s: %s", src->name, group && *group ? group : "Other"); else copy(out, cap, group && *group ? group : "Other"); }

/* ---- M3U, read as it arrives: #EXTINF's attributes and name, then the address on the next line ---- */
typedef struct { Set *out; const Src *src; int multi, last, count, has; char ln[8192]; size_t ll; char name[256], logo[300], group[96], tvg[96], extgrp[96]; } M3u;
static void attr(const char *l, const char *k, char *out, size_t cap) {
  out[0] = 0; char pat[32]; snprintf(pat, sizeof pat, "%s=\"", k); const char *p = strcasestr(l, pat); if (!p) return; p += strlen(pat);
  const char *e = strchr(p, '"'); size_t n = e ? (size_t)(e - p) : strlen(p); if (n >= cap) n = cap - 1; memcpy(out, p, n); out[n] = 0; }
static void trim(char *s) { size_t n = strlen(s); while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) s[--n] = 0; size_t a = 0; while (s[a] == ' ' || s[a] == '\t') a++; if (a) memmove(s, s + a, strlen(s + a) + 1); }
static void m3u_line(M3u *m, char *l) {
  trim(l); if (!l[0]) return;
  if (!strncmp(l, "\xef\xbb\xbf", 3)) memmove(l, l + 3, strlen(l + 3) + 1); /* (a byte-order mark) */
  if (!strncasecmp(l, "#EXTINF", 7)) {
    m->has = 1; attr(l, "tvg-logo", m->logo, sizeof m->logo); attr(l, "group-title", m->group, sizeof m->group); attr(l, "tvg-id", m->tvg, sizeof m->tvg);
    const char *nm = NULL; int q = 0; for (const char *p = l; *p; p++) { if (*p == '"') q = !q; else if (*p == ',' && !q) nm = p + 1; } /* (the name: after the last comma outside quotes) */
    copy(m->name, sizeof m->name, nm ? nm : ""); trim(m->name); if (!m->name[0]) attr(l, "tvg-name", m->name, sizeof m->name); return; }
  if (!strncasecmp(l, "#EXTGRP:", 8)) { copy(m->extgrp, sizeof m->extgrp, l + 8); trim(m->extgrp); return; }
  if (l[0] == '#') return;
  if (!m->has) return; /* (an address with no #EXTINF before it: not a channel of a playlist) */
  char g[96], gt[96], id[SB_ID]; copy(g, sizeof g, m->group[0] ? m->group : m->extgrp); group_title(gt, sizeof gt, m->src, g, m->multi);
  snprintf(id, sizeof id, "iptv:%s:%08x", m->src->id, fnv(l, fnv(m->tvg, fnv(m->name, 2166136261u))));
  m->count += add_ch(m->out, &m->last, gt, id, m->name, m->logo, l);
  m->has = 0; m->name[0] = m->logo[0] = m->group[0] = m->tvg[0] = 0; }
static int m3u_sink(const unsigned char *p, size_t n, void *ud) {
  M3u *m = ud; if (!p) return 1;
  for (size_t i = 0; i < n; i++) { char c = (char)p[i];
    if (c == '\n') { m->ln[m->ll] = 0; m3u_line(m, m->ln); m->ll = 0; }
    else if (m->ll + 1 < sizeof m->ln) m->ln[m->ll++] = c; }
  return m->out->total < MAXCHT; }
static int fetch_m3u(const Src *s, Set *out, int multi) {
  M3u *m = calloc(1, sizeof *m); if (!m) return 1; m->out = out; m->src = s; m->multi = multi; m->last = -1;
  int code = net_stream_sync(s->url, 180000, m3u_sink, m); if (m->ll) { m->ln[m->ll] = 0; m3u_line(m, m->ln); }
  int n = m->count; free(m);
  fprintf(stderr, "[iptv] m3u %s: HTTP %d, %d channels\n", s->name, code, n);
  if (n) return 0; return code <= 0 ? 1 : code >= 400 ? 2 : 3; }

/* ---- Xtream Codes: the live categories and streams from player_api.php ---- */
typedef struct { char *b; size_t n, cap, lim; } Mem;
static int mem_sink(const unsigned char *p, size_t n, void *ud) { Mem *m = ud; if (!p) return 1; if (m->n + n + 1 > m->lim) return 0;
  if (m->n + n + 1 > m->cap) { size_t nc = (m->n + n + 1) * 2; if (nc > m->lim) nc = m->lim; char *b = realloc(m->b, nc); if (!b) return 0; m->b = b; m->cap = nc; }
  memcpy(m->b + m->n, p, n); m->n += n; m->b[m->n] = 0; return 1; }
static void enc(const char *s, char *out, size_t cap) { size_t o = 0; for (; *s && o + 4 < cap; s++) { unsigned char c = (unsigned char)*s;
    if (isalnum(c) || strchr("-_.~", c)) out[o++] = (char)c; else o += (size_t)snprintf(out + o, cap - o, "%%%02X", c); } out[o] = 0; }
static void xt_base(const char *in, char *out, size_t cap) {
  char b[1024]; if (!strstr(in, "://")) snprintf(b, sizeof b, "http://%s", in); else copy(b, sizeof b, in); trim(b);
  char *q = strstr(b, "/player_api.php"); if (!q) q = strstr(b, "/get.php"); if (!q) q = strchr(strstr(b, "://") + 3, '?'); if (q) *q = 0;
  size_t n = strlen(b); while (n && b[n - 1] == '/') b[--n] = 0; copy(out, cap, b); }
static cJSON *xt_get(const char *base, const char *u, const char *p, const char *action, size_t lim, int *code) {
  char url[2048], ue[400], pe[400]; enc(u, ue, sizeof ue); enc(p, pe, sizeof pe);
  snprintf(url, sizeof url, "%s/player_api.php?username=%s&password=%s%s%s", base, ue, pe, action ? "&action=" : "", action ? action : "");
  Mem m = { 0 }; m.lim = lim; *code = net_stream_sync(url, 180000, mem_sink, &m); cJSON *j = m.b ? cJSON_Parse(m.b) : NULL; free(m.b); return j; }
static void idstr(const cJSON *o, const char *k, char *out, size_t cap) { const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k); out[0] = 0;
  if (cJSON_IsString(v) && v->valuestring) copy(out, cap, v->valuestring); else if (cJSON_IsNumber(v)) snprintf(out, cap, "%.0f", v->valuedouble); }
static int fetch_xtream(const Src *s, Set *out, int multi) {
  char base[1024]; xt_base(s->url, base, sizeof base); int code = 0;
  cJSON *cats = xt_get(base, s->user, s->pass, "get_live_categories", 16u << 20, &code);
  if (!cats) { fprintf(stderr, "[iptv] xtream %s: categories HTTP %d\n", s->name, code); return code <= 0 ? 1 : code >= 400 ? (code == 401 || code == 403 ? 4 : 2) : 4; }
  if (cJSON_IsObject(cats)) { const cJSON *ui = cJSON_GetObjectItemCaseSensitive(cats, "user_info"); int auth = (int)js_num(ui, "auth", 1); cJSON_Delete(cats); if (!auth || ui) return 4; return 3; }
  int nc = cJSON_GetArraySize(cats); char (*cid)[24] = calloc((size_t)(nc ? nc : 1), 24); char (*cnm)[96] = calloc((size_t)(nc ? nc : 1), 96);
  { int i = 0; const cJSON *c; cJSON_ArrayForEach(c, cats) { if (i >= nc) break; idstr(c, "category_id", cid[i], 24); copy(cnm[i], 96, js_str(c, "category_name", "")); i++; } }
  cJSON_Delete(cats);
  cJSON *st = xt_get(base, s->user, s->pass, "get_live_streams", 96u << 20, &code);
  if (!cJSON_IsArray(st)) { cJSON_Delete(st); free(cid); free(cnm); fprintf(stderr, "[iptv] xtream %s: streams HTTP %d\n", s->name, code); return code <= 0 ? 1 : code >= 400 ? 2 : 3; }
  char ue[400], pe[400]; enc(s->user, ue, sizeof ue); enc(s->pass, pe, sizeof pe);
  int n = 0, last = -1, lastC = -1; const cJSON *x;
  cJSON_ArrayForEach(x, st) {
    char sid[24], cat[24], url[2048], id[SB_ID], gt[96]; idstr(x, "stream_id", sid, sizeof sid); if (!sid[0]) continue; idstr(x, "category_id", cat, sizeof cat);
    const char *gname = "Other"; if (lastC >= 0 && !strcmp(cid[lastC], cat)) gname = cnm[lastC]; else for (int k = 0; k < nc; k++) if (!strcmp(cid[k], cat)) { gname = cnm[k]; lastC = k; break; }
    group_title(gt, sizeof gt, s, gname, multi);
    snprintf(url, sizeof url, "%s/live/%s/%s/%s.ts", base, ue, pe, sid); snprintf(id, sizeof id, "iptv:%s:x%s", s->id, sid);
    n += add_ch(out, &last, gt, id, js_str(x, "name", ""), js_str(x, "stream_icon", ""), url);
    if (out->total >= MAXCHT) break; }
  cJSON_Delete(st); free(cid); free(cnm);
  fprintf(stderr, "[iptv] xtream %s: %d channels\n", s->name, n);
  return n ? 0 : 3; }

/* ---- the worker: every source that is on, again while changes keep coming ---- */
static void *worker(void *arg) {
  (void)arg;
  for (;;) {
    Src list[MAXSRC]; pthread_mutex_lock(&SM); int n = nS, on = 0; memcpy(list, S, sizeof(Src) * (size_t)n); for (int i = 0; i < nS; i++) { S[i].busy = S[i].on; on += S[i].on; } want = 0; pthread_mutex_unlock(&SM);
    Set out; memset(&out, 0, sizeof out);
    for (int i = 0; i < n; i++) { if (!list[i].on) continue; int before = out.total;
      int err = !strcmp(list[i].kind, "xtream") ? fetch_xtream(&list[i], &out, on > 1) : fetch_m3u(&list[i], &out, on > 1);
      pthread_mutex_lock(&SM); for (int k = 0; k < nS; k++) if (!strcmp(S[k].id, list[i].id)) { S[k].n = out.total - before; S[k].err = err; S[k].busy = 0; } pthread_mutex_unlock(&SM); }
    pthread_mutex_lock(&SM); if (pendReady) set_free(&pend); pend = out; pendReady = 1; int again = want; if (!again) running = 0; pthread_mutex_unlock(&SM);
    if (!again) return NULL; }
}
void iptv_refresh(int force) {
  double now = app_now(); pthread_mutex_lock(&SM);
  if (running) { want = 1; pthread_mutex_unlock(&SM); return; }
  if (!force && now - lastAt < EVERY) { pthread_mutex_unlock(&SM); return; }
  lastAt = now; int on = 0; for (int i = 0; i < nS; i++) on += S[i].on;
  if (!on) { if (pendReady) set_free(&pend); memset(&pend, 0, sizeof pend); pendReady = cur.total > 0 || cur.ng > 0; pthread_mutex_unlock(&SM); return; } /* (none on: their channels go) */
  running = 1; pthread_mutex_unlock(&SM);
  pthread_t t; if (pthread_create(&t, NULL, worker, NULL)) { pthread_mutex_lock(&SM); running = 0; pthread_mutex_unlock(&SM); } else pthread_detach(t); }

/* ---- kept on this device ---- */
static void load(void) {
  const cJSON *a = store_root_node(STORE_KEY); const cJSON *o; pthread_mutex_lock(&SM); nS = 0;
  cJSON_ArrayForEach(o, a) { if (nS >= MAXSRC) break; Src *s = &S[nS]; memset(s, 0, sizeof *s);
    copy(s->id, sizeof s->id, js_str(o, "id", "")); copy(s->kind, sizeof s->kind, js_str(o, "kind", "m3u")); copy(s->name, sizeof s->name, js_str(o, "name", ""));
    copy(s->url, sizeof s->url, js_str(o, "url", "")); copy(s->user, sizeof s->user, js_str(o, "user", "")); copy(s->pass, sizeof s->pass, js_str(o, "pass", ""));
    s->on = js_num(o, "on", 1) != 0; if (s->id[0] && s->url[0]) nS++; }
  pthread_mutex_unlock(&SM); }
static void save(void) {
  cJSON *a = cJSON_CreateArray(); pthread_mutex_lock(&SM);
  for (int i = 0; i < nS; i++) { cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "id", S[i].id); cJSON_AddStringToObject(o, "kind", S[i].kind); cJSON_AddStringToObject(o, "name", S[i].name);
    cJSON_AddStringToObject(o, "url", S[i].url); if (S[i].user[0]) cJSON_AddStringToObject(o, "user", S[i].user); if (S[i].pass[0]) cJSON_AddStringToObject(o, "pass", S[i].pass);
    cJSON_AddNumberToObject(o, "on", S[i].on); cJSON_AddItemToArray(a, o); }
  pthread_mutex_unlock(&SM); store_root_set_node(STORE_KEY, a); }

/* ---- a channel's stream, answered on the next frame (as an addon's answer comes) ---- */
typedef struct { char id[SB_ID]; StreamPartCb part; StreamDoneCb done; void *ud; double at; } Ask;
static Ask Q[16]; static int nQ; static unsigned qTok = 0x7f000000u;
static int find(const char *id, int *g, int *k) { for (int i = 0; i < cur.ng; i++) for (int j = 0; j < cur.g[i].n; j++) if (!strcmp(cur.g[i].ch[j].id, id)) { *g = i; *k = j; return 1; } return 0; }
unsigned iptv_streams(const char *id, StreamPartCb part, StreamDoneCb done, void *ud) {
  if (nQ == 16) { memmove(Q, Q + 1, sizeof(Ask) * 15); nQ--; }
  Ask *a = &Q[nQ++]; copy(a->id, sizeof a->id, id); a->part = part; a->done = done; a->ud = ud; a->at = app_now(); return ++qTok; }
static void answer(void) {
  for (int i = 0; i < nQ;) { Ask a = Q[i]; int g, k, have = find(a.id, &g, &k);
    pthread_mutex_lock(&SM); int waiting = !loaded || running || pendReady; pthread_mutex_unlock(&SM);
    if (!have && waiting && app_now() - a.at < 40) { i++; continue; } /* (the lists are still on their way: it waits for them) */
    memmove(Q + i, Q + i + 1, sizeof(Ask) * (size_t)(nQ - i - 1)); nQ--;
    if (!have) { fprintf(stderr, "[iptv] %s: not in the lists now\n", a.id); if (a.done) a.done(0, a.ud); continue; }
    StreamGroup sg; memset(&sg, 0, sizeof sg); copy(sg.name, sizeof sg.name, "IPTV"); sg.items = calloc(1, sizeof(Stream)); if (!sg.items) { if (a.done) a.done(0, a.ud); continue; }
    Stream *s = &sg.items[0]; copy(s->addon, sizeof s->addon, "IPTV"); copy(s->name, sizeof s->name, cur.g[g].title); copy(s->title, sizeof s->title, cur.g[g].ch[k].name); copy(s->url, sizeof s->url, cur.g[g].url[k]);
    sg.n = 1; if (a.part) a.part(&sg, 0, a.ud); else free(sg.items); if (a.done) a.done(1, a.ud); }
}

void iptv_tick(void) {
  if (!loaded) { load(); pthread_mutex_lock(&SM); loaded = 1; pthread_mutex_unlock(&SM); iptv_refresh(1); }
  pthread_mutex_lock(&SM); int d = dirty; dirty = 0; pthread_mutex_unlock(&SM);
  if (d) { save(); iptv_refresh(1); }
  pthread_mutex_lock(&SM); if (pendReady) { set_free(&cur); cur = pend; memset(&pend, 0, sizeof pend); pendReady = 0; gen++; fprintf(stderr, "[iptv] %d groups, %d channels\n", cur.ng, cur.total); } pthread_mutex_unlock(&SM);
  if (nQ) answer();
  { static double chk; double now = app_now(); if (now - chk > 60) { chk = now; iptv_refresh(0); } }
}
unsigned iptv_gen(void) { return gen; }
int iptv_groups(void) { return cur.ng; }
int iptv_group(int g, const char **title, const LiveCh **ch) { if (g < 0 || g >= cur.ng) return -1; if (title) *title = cur.g[g].title; if (ch) *ch = cur.g[g].ch; return cur.g[g].n; }
int iptv_is(const char *id) { return id && !strncmp(id, "iptv:", 5); }
int iptv_count(void) { pthread_mutex_lock(&SM); int n = nS; pthread_mutex_unlock(&SM); return n; }

/* ---- the phone pages' side ---- */
char *iptv_list_json(void) {
  cJSON *a = cJSON_CreateArray(); pthread_mutex_lock(&SM);
  for (int i = 0; i < nS; i++) { cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "id", S[i].id); cJSON_AddStringToObject(o, "name", S[i].name); cJSON_AddStringToObject(o, "kind", S[i].kind);
    cJSON_AddNumberToObject(o, "on", S[i].on); cJSON_AddNumberToObject(o, "n", S[i].n); cJSON_AddNumberToObject(o, "err", S[i].err); cJSON_AddNumberToObject(o, "busy", S[i].busy || (running && S[i].on && !S[i].n && !S[i].err)); cJSON_AddItemToArray(a, o); }
  pthread_mutex_unlock(&SM); char *s = cJSON_PrintUnformatted(a); cJSON_Delete(a); return s; }
static void host_of(const char *url, char *out, size_t cap) { const char *h = strstr(url, "://"); h = h ? h + 3 : url; size_t n = strcspn(h, "/:?"); if (n >= cap) n = cap - 1; memcpy(out, h, n); out[n] = 0; }
int iptv_add(const char *kind, const char *name, const char *url, const char *user, const char *pass) {
  int xt = kind && !strcmp(kind, "xtream"); char u[1024]; copy(u, sizeof u, url); trim(u); if (!u[0]) return 0;
  if (!xt && strncasecmp(u, "http://", 7) && strncasecmp(u, "https://", 8)) return 0;
  if (xt && (!user || !*user || !pass || !*pass)) return 0;
  Src s; memset(&s, 0, sizeof s); copy(s.kind, sizeof s.kind, xt ? "xtream" : "m3u"); copy(s.url, sizeof s.url, u); copy(s.user, sizeof s.user, xt ? user : ""); copy(s.pass, sizeof s.pass, xt ? pass : "");
  copy(s.name, sizeof s.name, name); trim(s.name); if (!s.name[0]) host_of(u, s.name, sizeof s.name);
  snprintf(s.id, sizeof s.id, "%08x", fnv(s.user, fnv(s.url, fnv(s.kind, 2166136261u)))); s.on = 1;
  pthread_mutex_lock(&SM); int ok = nS < MAXSRC; for (int i = 0; ok && i < nS; i++) if (!strcmp(S[i].id, s.id)) ok = 0;
  if (ok) { S[nS++] = s; dirty = 1; } pthread_mutex_unlock(&SM); return ok; }
int iptv_remove(const char *id) { pthread_mutex_lock(&SM); int ok = 0; for (int i = 0; i < nS; i++) if (!strcmp(S[i].id, id)) { memmove(S + i, S + i + 1, sizeof(Src) * (size_t)(nS - i - 1)); nS--; ok = dirty = 1; break; } pthread_mutex_unlock(&SM); return ok; }
int iptv_toggle(const char *id) { pthread_mutex_lock(&SM); int ok = 0; for (int i = 0; i < nS; i++) if (!strcmp(S[i].id, id)) { S[i].on = !S[i].on; ok = dirty = 1; break; } pthread_mutex_unlock(&SM); return ok; }
