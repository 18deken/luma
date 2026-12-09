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
#include <time.h>
#include <zlib.h>
#include "core/i18n.h"
#include "core/httpd.h"
#include "core/stremio.h"

#define MAXSRC 12
#define MAXCHT 40000              /* channels kept over every source (a big Xtream account has 20 000 and more) */
#define EVERY (6 * 3600.0)        /* fetched again after this long */
#define STORE_KEY "iptvSources"   /* on this device only (the root's tree, never a profile's) */

typedef struct { char id[12], kind[8], name[64], url[1024], user[128], pass[128], epg[1024]; int on, n, err, busy, guide; } Src; /* epg: a guide address of its own (else the list's own, or Xtream's); guide: programmes found */
/* err: 0 fine, 1 no answer (network), 2 the server said no (HTTP), 3 no channels in it, 4 the account was refused */
typedef struct { char title[96]; LiveCh *ch; char **url, **ekey; int n, cap; } Grp; /* ekey: the channel's guide id (tvg-id, epg_channel_id) */
typedef struct { int ch; long long start, stop; char title[100]; } Prog;
typedef struct { Grp *g; int ng, cap, total;
  int nch, *chG, *chK, *hs, hcap;        /* every channel by one flat index, and its id -> that index */
  Prog *pg; int npg, pgcap, *pgFrom; } Set; /* the guide: programmes by channel, then by start; pgFrom[i]..pgFrom[i+1] are channel i's */

static void fetch_vod(const Src *list, int n); static void vod_take(void); static void send_tick(void); static unsigned vgen;
static pthread_mutex_t SM = PTHREAD_MUTEX_INITIALIZER;
static Src S[MAXSRC]; static int nS, loaded, dirty, want, running, pendReady; static Set cur, pend; static unsigned gen = 1; static double lastAt = -1e9;

static unsigned fnv(const char *s, unsigned h) { for (; s && *s; s++) h = (h ^ (unsigned char)*s) * 16777619u; return h; }
static void copy(char *d, size_t cap, const char *s) { snprintf(d, cap, "%s", s ? s : ""); }
static void set_free(Set *s) {
  for (int i = 0; i < s->ng; i++) { for (int k = 0; k < s->g[i].n; k++) { free(s->g[i].url[k]); free(s->g[i].ekey[k]); } free(s->g[i].url); free(s->g[i].ekey); free(s->g[i].ch); }
  free(s->g); free(s->chG); free(s->chK); free(s->hs); free(s->pg); free(s->pgFrom); memset(s, 0, sizeof *s); }
static int grp_of(Set *s, const char *title, int *last) {
  if (*last >= 0 && *last < s->ng && !strcmp(s->g[*last].title, title)) return *last;
  for (int i = 0; i < s->ng; i++) if (!strcmp(s->g[i].title, title)) return *last = i;
  if (s->ng == s->cap) { int nc = s->cap ? s->cap * 2 : 32; Grp *g = realloc(s->g, sizeof(Grp) * (size_t)nc); if (!g) return -1; s->g = g; s->cap = nc; }
  Grp *g = &s->g[s->ng]; memset(g, 0, sizeof *g); copy(g->title, sizeof g->title, title); return *last = s->ng++; }
static int add_ch(Set *s, int *last, const char *group, const char *id, const char *name, const char *logo, const char *url, const char *ekey) {
  if (s->total >= MAXCHT || !url || !*url || !name) return 0;
  int gi = grp_of(s, group && *group ? group : "Other", last); if (gi < 0) return 0; Grp *g = &s->g[gi];
  if (g->n == g->cap) { int nc = g->cap ? g->cap * 2 : 64; LiveCh *c = realloc(g->ch, sizeof(LiveCh) * (size_t)nc); if (!c) return 0; g->ch = c;
    char **u = realloc(g->url, sizeof(char *) * (size_t)nc); if (!u) return 0; g->url = u; char **e = realloc(g->ekey, sizeof(char *) * (size_t)nc); if (!e) return 0; g->ekey = e; g->cap = nc; }
  LiveCh *c = &g->ch[g->n]; memset(c, 0, sizeof *c);
  copy(c->id, sizeof c->id, id); copy(c->type, sizeof c->type, "tv"); copy(c->name, sizeof c->name, *name ? name : "?");
  if (logo && (!strncmp(logo, "http://", 7) || !strncmp(logo, "https://", 8)) && strlen(logo) < sizeof c->logo) { copy(c->logo, sizeof c->logo, logo); copy(c->poster, sizeof c->poster, logo); }
  g->url[g->n] = strdup(url); if (!g->url[g->n]) return 0; g->ekey[g->n] = ekey && *ekey ? strdup(ekey) : NULL; g->n++; s->total++; return 1; }
static void group_title(char *out, size_t cap, const Src *src, const char *group, int multi) {
  if (multi) snprintf(out, cap, "%s: %s", src->name, group && *group ? group : "Other"); else copy(out, cap, group && *group ? group : "Other"); }

/* ---- M3U, read as it arrives: #EXTINF's attributes and name, then the address on the next line ---- */
typedef struct { Set *out; const Src *src; int multi, last, count, has; char ln[8192]; size_t ll; char name[256], logo[300], group[96], tvg[96], extgrp[96], guide[1024]; } M3u;
static void attr(const char *l, const char *k, char *out, size_t cap) {
  out[0] = 0; char pat[32]; snprintf(pat, sizeof pat, "%s=\"", k); const char *p = strcasestr(l, pat); if (!p) return; p += strlen(pat);
  const char *e = strchr(p, '"'); size_t n = e ? (size_t)(e - p) : strlen(p); if (n >= cap) n = cap - 1; memcpy(out, p, n); out[n] = 0; }
static void trim(char *s) { size_t n = strlen(s); while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) s[--n] = 0; size_t a = 0; while (s[a] == ' ' || s[a] == '\t') a++; if (a) memmove(s, s + a, strlen(s + a) + 1); }
static void m3u_line(M3u *m, char *l) {
  trim(l); if (!l[0]) return;
  if (!strncmp(l, "\xef\xbb\xbf", 3)) memmove(l, l + 3, strlen(l + 3) + 1); /* (a byte-order mark) */
  if (!strncasecmp(l, "#EXTINF", 7)) {
    m->has = 1; attr(l, "tvg-logo", m->logo, sizeof m->logo); attr(l, "group-title", m->group, sizeof m->group); attr(l, "tvg-id", m->tvg, sizeof m->tvg);
    const char *nm = NULL; int q = 0; for (const char *p = l; *p; p++) { if (*p == '"') q = !q; else if (*p == ',' && !q) { nm = p + 1; break; } } /* (the name: all after the first comma outside the attributes' quotes; a name can hold commas) */
    copy(m->name, sizeof m->name, nm ? nm : ""); trim(m->name); if (!m->name[0]) attr(l, "tvg-name", m->name, sizeof m->name); return; }
  if (!strncasecmp(l, "#EXTM3U", 7)) { attr(l, "url-tvg", m->guide, sizeof m->guide); if (!m->guide[0]) attr(l, "x-tvg-url", m->guide, sizeof m->guide); char *c = strchr(m->guide, ','); if (c) *c = 0; trim(m->guide); return; } /* (its guide: the first of them) */
  if (!strncasecmp(l, "#EXTGRP:", 8)) { copy(m->extgrp, sizeof m->extgrp, l + 8); trim(m->extgrp); return; }
  if (l[0] == '#') return;
  if (!m->has) return; /* (an address with no #EXTINF before it: not a channel of a playlist) */
  char g[96], gt[96], id[SB_ID]; copy(g, sizeof g, m->group[0] ? m->group : m->extgrp); group_title(gt, sizeof gt, m->src, g, m->multi);
  snprintf(id, sizeof id, "iptv:%s:%08x", m->src->id, fnv(l, fnv(m->tvg, fnv(m->name, 2166136261u))));
  m->count += add_ch(m->out, &m->last, gt, id, m->name, m->logo, l, m->tvg);
  m->has = 0; m->name[0] = m->logo[0] = m->group[0] = m->tvg[0] = 0; }
static int m3u_sink(const unsigned char *p, size_t n, void *ud) {
  M3u *m = ud; if (!p) return 1;
  for (size_t i = 0; i < n; i++) { char c = (char)p[i];
    if (c == '\n') { m->ln[m->ll] = 0; m3u_line(m, m->ln); m->ll = 0; }
    else if (m->ll + 1 < sizeof m->ln) m->ln[m->ll++] = c; }
  return m->out->total < MAXCHT; }
static int fetch_m3u(const Src *s, Set *out, int multi, char *guide, size_t gcap) {
  M3u *m = calloc(1, sizeof *m); if (!m) return 1; m->out = out; m->src = s; m->multi = multi; m->last = -1;
  int code = net_stream_sync(s->url, 180000, m3u_sink, m); if (m->ll) { m->ln[m->ll] = 0; m3u_line(m, m->ln); }
  int n = m->count; if (guide) snprintf(guide, gcap, "%s", m->guide); free(m);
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
    n += add_ch(out, &last, gt, id, js_str(x, "name", ""), js_str(x, "stream_icon", ""), url, js_str(x, "epg_channel_id", ""));
    if (out->total >= MAXCHT) break; }
  cJSON_Delete(st); free(cid); free(cnm);
  fprintf(stderr, "[iptv] xtream %s: %d channels\n", s->name, n);
  return n ? 0 : 3; }

/* ---- the guide (XMLTV): the programmes of the channels we have, from two hours ago to sixteen ahead ---- */
static unsigned hstr(const char *s) { unsigned h = 2166136261u; for (; *s; s++) h = (h ^ (unsigned char)tolower((unsigned char)*s)) * 16777619u; return h ? h : 1; }
static void norm_name(const char *in, char *out, size_t cap) { /* a name to match on: letters and digits only, lower case, "HD"/"FHD"/"4K" and the like at its end dropped */
  size_t o = 0; for (; *in && o + 1 < cap; in++) { unsigned char c = (unsigned char)*in; if (isalnum(c)) out[o++] = (char)tolower(c); else if (c >= 0x80) out[o++] = (char)c; } out[o] = 0;
  static const char *tail[] = { "fhd", "uhd", "hd", "sd", "4k", "hevc", "h265" }; for (int r = 0; r < 2; r++) for (size_t i = 0; i < sizeof tail / sizeof *tail; i++) { size_t n = strlen(out), t = strlen(tail[i]); if (n > t + 2 && !strcmp(out + n - t, tail[i])) out[n - t] = 0; } }
static void index_build(Set *s) { /* the flat index and the id hash (open addressing, twice the channels) */
  s->nch = s->total; s->chG = malloc(sizeof(int) * (size_t)(s->nch + 1)); s->chK = malloc(sizeof(int) * (size_t)(s->nch + 1)); s->hcap = 64; while (s->hcap < s->nch * 2) s->hcap <<= 1;
  s->hs = malloc(sizeof(int) * (size_t)s->hcap); if (!s->chG || !s->chK || !s->hs) { s->nch = 0; return; } for (int i = 0; i < s->hcap; i++) s->hs[i] = -1;
  int f = 0; for (int g = 0; g < s->ng; g++) for (int k = 0; k < s->g[g].n; k++, f++) { s->chG[f] = g; s->chK[f] = k; unsigned h = hstr(s->g[g].ch[k].id) & (unsigned)(s->hcap - 1); while (s->hs[h] >= 0) h = (h + 1) & (unsigned)(s->hcap - 1); s->hs[h] = f; } }
static int flat_of(const Set *s, const char *id) { if (!s->hs || !s->nch) return -1; unsigned h = hstr(id) & (unsigned)(s->hcap - 1);
  while (s->hs[h] >= 0) { int f = s->hs[h]; if (!strcmp(s->g[s->chG[f]].ch[s->chK[f]].id, id)) return f; h = (h + 1) & (unsigned)(s->hcap - 1); } return -1; }
/* a key -> channels map (several channels can share a guide id): keys kept by hash, each with the flat indices */
typedef struct { unsigned h; char *k; int *v; int n; } KEnt; typedef struct { KEnt *e; int cap, n; } KMap;
static void km_add(KMap *m, const char *k, int v) { if (!k || !*k) return;
  if (m->n * 2 >= m->cap) { int nc = m->cap ? m->cap * 2 : 1024; KEnt *ne = calloc((size_t)nc, sizeof(KEnt)); if (!ne) return; for (int i = 0; i < m->cap; i++) if (m->e[i].k) { unsigned j = m->e[i].h & (unsigned)(nc - 1); while (ne[j].k) j = (j + 1) & (unsigned)(nc - 1); ne[j] = m->e[i]; } free(m->e); m->e = ne; m->cap = nc; }
  unsigned h = hstr(k), j = h & (unsigned)(m->cap - 1); while (m->e[j].k && (m->e[j].h != h || strcasecmp(m->e[j].k, k))) j = (j + 1) & (unsigned)(m->cap - 1);
  KEnt *e = &m->e[j]; if (!e->k) { e->k = strdup(k); e->h = h; m->n++; } for (int i = 0; i < e->n; i++) if (e->v[i] == v) return;
  int *nv = realloc(e->v, sizeof(int) * (size_t)(e->n + 1)); if (!nv) return; e->v = nv; e->v[e->n++] = v; }
static const KEnt *km_get(const KMap *m, const char *k) { if (!m->cap || !k || !*k) return NULL; unsigned h = hstr(k), j = h & (unsigned)(m->cap - 1);
  while (m->e[j].k) { if (m->e[j].h == h && !strcasecmp(m->e[j].k, k)) return &m->e[j]; j = (j + 1) & (unsigned)(m->cap - 1); } return NULL; }
static void km_free(KMap *m) { for (int i = 0; i < m->cap; i++) { free(m->e[i].k); free(m->e[i].v); } free(m->e); memset(m, 0, sizeof *m); }
static long long days_civil(int y, int m, int d) { y -= m <= 2; long long era = (y >= 0 ? y : y - 399) / 400; unsigned yoe = (unsigned)(y - era * 400), doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1), doe = yoe * 365 + yoe / 4 - yoe / 100 + doy; return era * 146097 + (long long)doe - 719468; }
static long long xml_time(const char *t) { /* "20261208140000 +0100" -> seconds since 1970 (UTC) */
  int Y, M, D, h, mi, se = 0; if (!t || sscanf(t, "%4d%2d%2d%2d%2d%2d", &Y, &M, &D, &h, &mi, &se) < 5) return 0;
  long long v = days_civil(Y, M, D) * 86400 + h * 3600 + mi * 60 + se; const char *z = t + 14; while (*z == ' ') z++;
  if ((*z == '+' || *z == '-') && isdigit((unsigned char)z[1])) { int oh = (z[1] - '0') * 10 + (z[2] - '0'), om = (z[3] - '0') * 10 + (z[4] - '0'); long long off = oh * 3600 + om * 60; v += *z == '+' ? -off : off; }
  return v; }
static void xattr(const char *el, const char *end, const char *k, char *out, size_t cap) { /* an attribute inside an element's opening tag */
  out[0] = 0; size_t kl = strlen(k); const char *gt = memchr(el, '>', (size_t)(end - el)); if (!gt) gt = end;
  for (const char *p = el; p + kl + 2 < gt; p++) if ((p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\n') && !strncmp(p, k, kl) && p[kl] == '=' && (p[kl + 1] == '"' || p[kl + 1] == '\'')) {
    char q = p[kl + 1]; const char *a = p + kl + 2, *b = memchr(a, q, (size_t)(gt - a)); if (!b) return; size_t n = (size_t)(b - a); if (n >= cap) n = cap - 1; memcpy(out, a, n); out[n] = 0; return; } }
static void unent(char *s, size_t cap) { /* &amp; &lt; &gt; &quot; &apos; &#n; &#xn; (and CDATA's brackets) */
  char *r = s, *w = s; if (!strncmp(r, "<![CDATA[", 9)) { r += 9; char *e = strstr(r, "]]>"); if (e) *e = 0; }
  while (*r) { if (*r == '&') { char *e = strchr(r, ';'); if (e && e - r < 10) { unsigned cp = 0; int ok = 1;
        if (!strncmp(r, "&amp;", 5)) cp = '&'; else if (!strncmp(r, "&lt;", 4)) cp = '<'; else if (!strncmp(r, "&gt;", 4)) cp = '>'; else if (!strncmp(r, "&quot;", 6)) cp = '"'; else if (!strncmp(r, "&apos;", 6)) cp = '\'';
        else if (r[1] == '#') cp = (unsigned)strtoul(r + 2 + (r[2] == 'x' || r[2] == 'X'), NULL, r[2] == 'x' || r[2] == 'X' ? 16 : 10); else ok = 0;
        if (ok && cp) { if (cp < 0x80) *w++ = (char)cp; else if (cp < 0x800) { *w++ = (char)(0xc0 | cp >> 6); *w++ = (char)(0x80 | (cp & 63)); } else { *w++ = (char)(0xe0 | cp >> 12); *w++ = (char)(0x80 | ((cp >> 6) & 63)); *w++ = (char)(0x80 | (cp & 63)); } r = e + 1; continue; } } }
    *w++ = *r++; } *w = 0; (void)cap; }
static void inner(const char *el, const char *end, const char *tag, char *out, size_t cap) { /* the text of the first <tag ...>...</tag> inside */
  out[0] = 0; char o[24], c[24]; snprintf(o, sizeof o, "<%s", tag); snprintf(c, sizeof c, "</%s>", tag); size_t ol = strlen(o);
  for (const char *p = el; p + ol < end; p++) if (!strncmp(p, o, ol) && (p[ol] == '>' || p[ol] == ' ')) { const char *a = memchr(p, '>', (size_t)(end - p)); if (!a) return; a++;
    const char *b = a; while (b + strlen(c) <= end && strncmp(b, c, strlen(c))) b++; size_t n = (size_t)(b - a); if (n >= cap) n = cap - 1; memcpy(out, a, n); out[n] = 0; unent(out, cap);
    if (n == cap - 1) { size_t L = strlen(out), i = L; while (i > 0 && (out[i - 1] & 0xc0) == 0x80) i--; if (i > 0) { unsigned char ld = (unsigned char)out[i - 1]; size_t need = ld >= 0xf0 ? 4 : ld >= 0xe0 ? 3 : ld >= 0xc0 ? 2 : 1; if (L - (i - 1) < need) out[i - 1] = 0; } } /* (cut short: no half a letter at its end) */
    return; } }
typedef struct { Set *s; KMap *byKey, *byName, xmap; long long from, to; int found; char *b; size_t n, cap; int gz; z_stream z; int zok, sniffed; } Xml;
static void xml_el(Xml *x, const char *el, const char *end, int prog) {
  char id[160]; if (!prog) { xattr(el, end, "id", id, sizeof id); if (!id[0]) return;
      const KEnt *e = km_get(x->byKey, id); if (e) for (int i = 0; i < e->n; i++) km_add(&x->xmap, id, e->v[i]);
      for (const char *p = el; p < end; ) { const char *d = strstr(p, "<display-name"); if (!d || d >= end) break; char nm[200], nn[200]; inner(d, end, "display-name", nm, sizeof nm); norm_name(nm, nn, sizeof nn);
        const KEnt *f = km_get(x->byName, nn); if (f) for (int i = 0; i < f->n; i++) km_add(&x->xmap, id, f->v[i]); p = d + 13; }
      return; }
  xattr(el, end, "channel", id, sizeof id); if (!id[0]) return;
  char st[40], sp[40]; xattr(el, end, "start", st, sizeof st); xattr(el, end, "stop", sp, sizeof sp); long long a = xml_time(st), b = xml_time(sp); if (!a) return; if (!b) b = a + 1800;
  if (b < x->from || a > x->to) return;
  const KEnt *e = km_get(&x->xmap, id); if (!e) e = km_get(x->byKey, id); if (!e) return; /* (a guide with no <channel> list: its ids against the channels' own) */
  char t[100]; inner(el, end, "title", t, sizeof t); if (!t[0]) return;
  Set *s = x->s; for (int i = 0; i < e->n; i++) { if (s->npg >= 400000) return; if (s->npg == s->pgcap) { int nc = s->pgcap ? s->pgcap * 2 : 4096; Prog *np = realloc(s->pg, sizeof(Prog) * (size_t)nc); if (!np) return; s->pg = np; s->pgcap = nc; }
    Prog *p = &s->pg[s->npg++]; p->ch = e->v[i]; p->start = a; p->stop = b; snprintf(p->title, sizeof p->title, "%s", t); x->found++; } }
static void xml_feed(Xml *x, const char *p, size_t n) { /* the text as it comes: whole <channel> and <programme> elements taken out of it */
  if (x->n + n + 1 > x->cap) { size_t nc = (x->n + n + 1) * 2; char *nb = realloc(x->b, nc); if (!nb) return; x->b = nb; x->cap = nc; } memcpy(x->b + x->n, p, n); x->n += n; x->b[x->n] = 0;
  size_t i = 0; for (;;) { char *lt = memchr(x->b + i, '<', x->n - i); if (!lt) { i = x->n; break; } size_t at = (size_t)(lt - x->b);
    int prog = !strncmp(lt, "<programme", 10) && (lt[10] == ' ' || lt[10] == '>'), chan = !strncmp(lt, "<channel", 8) && (lt[8] == ' ' || lt[8] == '>');
    if (!prog && !chan) { if (x->n - at < 12) { i = at; break; } i = at + 1; continue; }
    const char *close = prog ? "</programme>" : "</channel>"; char *e = strstr(lt, close); if (!e) { if (x->n - at > (1u << 20)) i = at + 1; else { i = at; break; } continue; } /* (an element cut by the chunk: wait for the rest; a runaway one passed over) */
    e += strlen(close); xml_el(x, lt, e, prog); i = (size_t)(e - x->b); }
  if (i) { memmove(x->b, x->b + i, x->n - i); x->n -= i; x->b[x->n] = 0; } }
static int xml_sink(const unsigned char *p, size_t n, void *ud) {
  Xml *x = ud; if (!p) return 1;
  if (!x->sniffed && n) { x->sniffed = 1; x->gz = n >= 2 && p[0] == 0x1f && p[1] == 0x8b; if (x->gz) { memset(&x->z, 0, sizeof x->z); x->zok = inflateInit2(&x->z, 16 + MAX_WBITS) == Z_OK; } }
  if (!x->gz) { xml_feed(x, (const char *)p, n); return 1; }
  if (!x->zok) return 0; unsigned char out[65536]; x->z.next_in = (unsigned char *)p; x->z.avail_in = (unsigned)n;
  while (x->z.avail_in) { x->z.next_out = out; x->z.avail_out = sizeof out; int r = inflate(&x->z, Z_NO_FLUSH); size_t got = sizeof out - x->z.avail_out; if (got) xml_feed(x, (const char *)out, got);
    if (r == Z_STREAM_END) { inflateReset(&x->z); continue; } if (r != Z_OK && r != Z_BUF_ERROR) return 0; if (r == Z_BUF_ERROR && !got) break; }
  return 1; }
static int prog_cmp(const void *a, const void *b) { const Prog *x = a, *y = b; if (x->ch != y->ch) return x->ch < y->ch ? -1 : 1; return x->start < y->start ? -1 : x->start > y->start; }
/* the guides of every source that is on: each one's own address (Xtream: xmltv.php; M3U: the list's url-tvg, or the one given) */
static void fetch_guides(Set *s, const Src *list, int n, char guides[][1024]) {
  index_build(s); if (!s->nch) return;
  KMap byKey = { 0 }, byName = { 0 }; char nn[200];
  for (int f = 0; f < s->nch; f++) { const Grp *g = &s->g[s->chG[f]]; int k = s->chK[f]; if (g->ekey[k]) km_add(&byKey, g->ekey[k], f); norm_name(g->ch[k].name, nn, sizeof nn); km_add(&byName, nn, f); }
  long long now = (long long)time(NULL);
  for (int i = 0; i < n; i++) { if (!list[i].on || !guides[i][0]) continue;
    Xml *x = calloc(1, sizeof *x); if (!x) break; x->s = s; x->byKey = &byKey; x->byName = &byName; x->from = now - 2 * 3600; x->to = now + 16 * 3600;
    int code = net_stream_sync(guides[i], 240000, xml_sink, x); if (x->zok) inflateEnd(&x->z);
    fprintf(stderr, "[iptv] guide for %s: HTTP %d, %d programmes\n", list[i].name, code, x->found);
    pthread_mutex_lock(&SM); for (int k = 0; k < nS; k++) if (!strcmp(S[k].id, list[i].id)) S[k].guide = x->found; pthread_mutex_unlock(&SM);
    km_free(&x->xmap); free(x->b); free(x); }
  km_free(&byKey); km_free(&byName);
  if (s->npg) qsort(s->pg, (size_t)s->npg, sizeof(Prog), prog_cmp);
  { int w = 0; for (int r = 0; r < s->npg; r++) if (!w || s->pg[r].ch != s->pg[w - 1].ch || s->pg[r].start != s->pg[w - 1].start) s->pg[w++] = s->pg[r]; s->npg = w; } /* (the same programme twice: once) */
  s->pgFrom = malloc(sizeof(int) * (size_t)(s->nch + 1)); if (!s->pgFrom) return; int r = 0; for (int f = 0; f <= s->nch; f++) { while (r < s->npg && s->pg[r].ch < f) r++; s->pgFrom[f] = r; } }

/* ---- the worker: every source that is on, again while changes keep coming ---- */
static void *worker(void *arg) {
  (void)arg;
  for (;;) {
    Src list[MAXSRC]; pthread_mutex_lock(&SM); int n = nS, on = 0; memcpy(list, S, sizeof(Src) * (size_t)n); for (int i = 0; i < nS; i++) { S[i].busy = S[i].on; on += S[i].on; } want = 0; pthread_mutex_unlock(&SM);
    Set out; memset(&out, 0, sizeof out); static char guides[MAXSRC][1024];
    for (int i = 0; i < n; i++) { guides[i][0] = 0; if (!list[i].on) continue; int before = out.total; int xt = !strcmp(list[i].kind, "xtream");
      int err = xt ? fetch_xtream(&list[i], &out, on > 1) : fetch_m3u(&list[i], &out, on > 1, guides[i], sizeof guides[i]);
      if (list[i].epg[0]) snprintf(guides[i], sizeof guides[i], "%s", list[i].epg); /* (one given by hand: it wins) */
      else if (xt && !err) { char base[1024], ue[400], pe[400]; xt_base(list[i].url, base, sizeof base); enc(list[i].user, ue, sizeof ue); enc(list[i].pass, pe, sizeof pe); snprintf(guides[i], sizeof guides[i], "%s/xmltv.php?username=%s&password=%s", base, ue, pe); }
      pthread_mutex_lock(&SM); for (int k = 0; k < nS; k++) if (!strcmp(S[k].id, list[i].id)) { S[k].n = out.total - before; S[k].err = err; S[k].busy = 0; } pthread_mutex_unlock(&SM); }
    fetch_vod(list, n); /* (Xtream's films and series: the local addon's; before the guides, which can take minutes) */
    { int on2 = 0; for (int i = 0; i < n; i++) on2 += list[i].on; if (on2 && out.total) fetch_guides(&out, list, n, guides); else index_build(&out); } /* (the channels first, then their guide) */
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
    copy(s->url, sizeof s->url, js_str(o, "url", "")); copy(s->user, sizeof s->user, js_str(o, "user", "")); copy(s->pass, sizeof s->pass, js_str(o, "pass", "")); copy(s->epg, sizeof s->epg, js_str(o, "epg", ""));
    s->on = js_num(o, "on", 1) != 0; if (s->id[0] && s->url[0]) nS++; }
  pthread_mutex_unlock(&SM); }
static void save(void) {
  cJSON *a = cJSON_CreateArray(); pthread_mutex_lock(&SM);
  for (int i = 0; i < nS; i++) { cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "id", S[i].id); cJSON_AddStringToObject(o, "kind", S[i].kind); cJSON_AddStringToObject(o, "name", S[i].name);
    cJSON_AddStringToObject(o, "url", S[i].url); if (S[i].user[0]) cJSON_AddStringToObject(o, "user", S[i].user); if (S[i].pass[0]) cJSON_AddStringToObject(o, "pass", S[i].pass); if (S[i].epg[0]) cJSON_AddStringToObject(o, "epg", S[i].epg);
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
  vod_take(); send_tick();
  { static unsigned put = ~0u; static double at; double now = app_now(); if (put != vgen || now - at > 5) { put = vgen; at = now; sb_addons_put_local(iptv_addon_entry(NULL)); } }
  /* (the films and series in this device's addon list, checked every few seconds: a sync or a profile can put the list back
     without them; and the little server that answers for them kept on, as it closes after a while unless asked again) */
  { static double chk; double now = app_now(); if (now - chk > 60) { chk = now; iptv_refresh(0); } }
}
unsigned iptv_gen(void) { return gen; }
/* the guide: what is on now on a channel and what comes next (main thread) */
int iptv_epg(const char *id, IptvProg *now, IptvProg *next) {
  if (now) memset(now, 0, sizeof *now); if (next) memset(next, 0, sizeof *next); if (!iptv_is(id) || !cur.pgFrom) return 0;
  int f = flat_of(&cur, id); if (f < 0) return 0; long long t = (long long)time(NULL); int got = 0;
  for (int r = cur.pgFrom[f]; r < cur.pgFrom[f + 1]; r++) { const Prog *p = &cur.pg[r];
    if (p->start <= t && t < p->stop) { if (now) { snprintf(now->title, sizeof now->title, "%s", p->title); now->start = (double)p->start; now->stop = (double)p->stop; } got |= 1;
      if (r + 1 < cur.pgFrom[f + 1] && next) { const Prog *q = &cur.pg[r + 1]; snprintf(next->title, sizeof next->title, "%s", q->title); next->start = (double)q->start; next->stop = (double)q->stop; got |= 2; } break; }
    if (p->start > t) { if (next) { snprintf(next->title, sizeof next->title, "%s", p->title); next->start = (double)p->start; next->stop = (double)p->stop; } got |= 2; break; } }
  return got; }
static void hhmm(double t, char *out, size_t cap) { time_t tt = (time_t)t; struct tm lt; localtime_r(&tt, &lt); strftime(out, cap, "%H:%M", &lt); }
int iptv_epg_lines(const char *id, char *nowLine, size_t ncap, float *progress, char *nextLine, size_t xcap) {
  IptvProg a, b; int got = iptv_epg(id, &a, &b); if (nowLine && ncap) nowLine[0] = 0; if (nextLine && xcap) nextLine[0] = 0; if (progress) *progress = -1; if (!got) return 0;
  char t0[8], t1[8];
  if ((got & 1) && nowLine) { hhmm(a.start, t0, sizeof t0); hhmm(a.stop, t1, sizeof t1); snprintf(nowLine, ncap, "%s  \xc2\xb7  %s\xe2\x80\x93%s", a.title, t0, t1);
    if (progress && a.stop > a.start) { double k = ((double)time(NULL) - a.start) / (a.stop - a.start); *progress = (float)(k < 0 ? 0 : k > 1 ? 1 : k); } }
  if ((got & 2) && nextLine) { hhmm(b.start, t0, sizeof t0); snprintf(nextLine, xcap, "%s %s  %s", T("Next"), t0, b.title); }
  return got; }
int iptv_groups(void) { return cur.ng; }
int iptv_group(int g, const char **title, const LiveCh **ch) { if (g < 0 || g >= cur.ng) return -1; if (title) *title = cur.g[g].title; if (ch) *ch = cur.g[g].ch; return cur.g[g].n; }
int iptv_is(const char *id) { return id && !strncmp(id, "iptv:", 5); }
int iptv_count(void) { pthread_mutex_lock(&SM); int n = nS; pthread_mutex_unlock(&SM); return n; }

/* ---- the phone pages' side ---- */
char *iptv_list_json(void) {
  cJSON *a = cJSON_CreateArray(); pthread_mutex_lock(&SM);
  for (int i = 0; i < nS; i++) { cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "id", S[i].id); cJSON_AddStringToObject(o, "name", S[i].name); cJSON_AddStringToObject(o, "kind", S[i].kind);
    cJSON_AddNumberToObject(o, "on", S[i].on); cJSON_AddNumberToObject(o, "n", S[i].n); cJSON_AddNumberToObject(o, "err", S[i].err); cJSON_AddNumberToObject(o, "guide", S[i].guide); cJSON_AddNumberToObject(o, "busy", S[i].busy || (running && S[i].on && !S[i].n && !S[i].err)); cJSON_AddItemToArray(a, o); }
  pthread_mutex_unlock(&SM); char *s = cJSON_PrintUnformatted(a); cJSON_Delete(a); return s; }
static void host_of(const char *url, char *out, size_t cap) { const char *h = strstr(url, "://"); h = h ? h + 3 : url; size_t n = strcspn(h, "/:?"); if (n >= cap) n = cap - 1; memcpy(out, h, n); out[n] = 0; }
int iptv_add(const char *kind, const char *name, const char *url, const char *user, const char *pass, const char *epg) {
  int xt = kind && !strcmp(kind, "xtream"); char u[1024]; copy(u, sizeof u, url); trim(u); if (!u[0]) return 0;
  if (!xt && strncasecmp(u, "http://", 7) && strncasecmp(u, "https://", 8)) return 0;
  if (xt && (!user || !*user || !pass || !*pass)) return 0;
  Src s; memset(&s, 0, sizeof s); copy(s.kind, sizeof s.kind, xt ? "xtream" : "m3u"); copy(s.url, sizeof s.url, u); copy(s.user, sizeof s.user, xt ? user : ""); copy(s.pass, sizeof s.pass, xt ? pass : "");
  copy(s.name, sizeof s.name, name); trim(s.name); if (epg && (!strncasecmp(epg, "http://", 7) || !strncasecmp(epg, "https://", 8))) { copy(s.epg, sizeof s.epg, epg); trim(s.epg); } if (!s.name[0]) host_of(u, s.name, sizeof s.name);
  snprintf(s.id, sizeof s.id, "%08x", fnv(s.user, fnv(s.url, fnv(s.kind, 2166136261u)))); s.on = 1;
  pthread_mutex_lock(&SM); int ok = nS < MAXSRC; for (int i = 0; ok && i < nS; i++) if (!strcmp(S[i].id, s.id)) ok = 0;
  if (ok) { S[nS++] = s; dirty = 1; } pthread_mutex_unlock(&SM); return ok; }
int iptv_remove(const char *id) { pthread_mutex_lock(&SM); int ok = 0; for (int i = 0; i < nS; i++) if (!strcmp(S[i].id, id)) { memmove(S + i, S + i + 1, sizeof(Src) * (size_t)(nS - i - 1)); nS--; ok = dirty = 1; break; } pthread_mutex_unlock(&SM); return ok; }
int iptv_toggle(const char *id) { pthread_mutex_lock(&SM); int ok = 0; for (int i = 0; i < nS; i++) if (!strcmp(S[i].id, id)) { S[i].on = !S[i].on; ok = dirty = 1; break; } pthread_mutex_unlock(&SM); return ok; }

/* ==== Movies and series of the Xtream accounts (VOD), as a local addon ====
   The worker reads each account's VOD and series lists (names, pictures, categories, when added); the app's addon
   machinery asks for them through the app's own little server (core/httpd.c, "/iptv/addon/..."), as from any addon:
   a catalog per account and kind (the categories as its genres; search; pages of 100), a title's page (read from the
   account when asked: get_vod_info / get_series_info, the last ones kept) and its stream. The addon is added to this
   device's list of addons only (core/stremio.c: sb_addons), never to the account's. Ids: iptvx:<source>:m<vod id>,
   iptvx:<source>:s<series id>, an episode iptvx:<source>:s<series id>:<season>:<episode>. */
typedef struct { int id, cat, year; float rating; long long added; char name[120], ext[8]; char *icon; } VItem;
typedef struct { char id[12], name[64], base[1024], user[128], pass[128]; char (*mc)[96]; int nmc; VItem *mv; int nmv; char (*sc)[96]; int nsc; VItem *sv; int nsv; } VSrc;
static pthread_mutex_t VM = PTHREAD_MUTEX_INITIALIZER; static VSrc V[MAXSRC]; static int nV; static unsigned vgen;
static VSrc VN[MAXSRC]; static int nVN, vReady; /* (the worker's next set, taken in by the main thread) */
static void vsrc_free(VSrc *v) { for (int i = 0; i < v->nmv; i++) free(v->mv[i].icon); for (int i = 0; i < v->nsv; i++) free(v->sv[i].icon); free(v->mv); free(v->sv); free(v->mc); free(v->sc); memset(v, 0, sizeof *v); }
static int vitem_cmp(const void *a, const void *b) { const VItem *x = a, *y = b; if (x->added != y->added) return x->added > y->added ? -1 : 1; return y->id - x->id; } /* newest first */
static long long jnum(const cJSON *o, const char *k) { const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k); if (cJSON_IsNumber(v)) return (long long)v->valuedouble; if (cJSON_IsString(v) && v->valuestring) return atoll(v->valuestring); return 0; }
static int cat_index(char (*ids)[24], int n, const char *cid) { for (int i = 0; i < n; i++) if (!strcmp(ids[i], cid)) return i; return -1; }
static int read_cats(const char *base, const Src *s, const char *action, char (**names)[96], char (**ids)[24]) {
  int code; cJSON *c = xt_get(base, s->user, s->pass, action, 16u << 20, &code); int n = cJSON_IsArray(c) ? cJSON_GetArraySize(c) : 0;
  *names = calloc((size_t)(n + 1), 96); *ids = calloc((size_t)(n + 1), 24); int i = 0; const cJSON *x;
  if (n && *names && *ids) cJSON_ArrayForEach(x, c) { if (i >= n) break; idstr(x, "category_id", (*ids)[i], 24); copy((*names)[i], 96, js_str(x, "category_name", "")); i++; }
  cJSON_Delete(c); return i; }
/* a list of thousands of titles (tens of MB) read as it arrives, one object at a time: never the whole answer in memory */
typedef struct { char *b; size_t n, cap; int depth, str, esc, bad; void (*each)(const cJSON *o, void *ud); void *ud; } Split;
static int split_sink(const unsigned char *p, size_t n, void *ud) {
  Split *x = ud;
  for (size_t i = 0; i < n; i++) { char c = (char)p[i];
    if (!x->depth) { if (c == '{') { x->depth = 1; x->n = 0; x->str = x->esc = 0; } else continue; }
    else if (x->str) { if (x->esc) x->esc = 0; else if (c == '\\') x->esc = 1; else if (c == '"') x->str = 0; }
    else if (c == '"') x->str = 1; else if (c == '{' || c == '[') x->depth++; else if (c == '}' || c == ']') x->depth--;
    if (x->n + 2 > x->cap) { size_t nc = x->cap ? x->cap * 2 : 4096; if (nc > (8u << 20)) { x->bad = 1; return 0; } char *nb = realloc(x->b, nc); if (!nb) { x->bad = 1; return 0; } x->b = nb; x->cap = nc; }
    x->b[x->n++] = c;
    if (!x->depth) { x->b[x->n] = 0; cJSON *o = cJSON_Parse(x->b); if (o) { x->each(o, x->ud); cJSON_Delete(o); } x->n = 0; } }
  return 1; }
typedef struct { VItem *v; int n, cap, series, nc; char (*ids)[24]; } Items;
static void item_one(const cJSON *x, void *ud) {
  Items *I = ud; int series = I->series; int id = (int)jnum(x, series ? "series_id" : "stream_id"); if (id <= 0) return;
  const char *nm = js_str(x, "name", ""); if (!*nm) return;
  if (I->n >= I->cap) { int nc = I->cap ? I->cap * 2 : 1024; if (nc > 400000) return; VItem *nv = realloc(I->v, sizeof(VItem) * (size_t)nc); if (!nv) return; I->v = nv; I->cap = nc; }
  VItem *it = &I->v[I->n]; memset(it, 0, sizeof *it); it->id = id; copy(it->name, sizeof it->name, nm);
  char cid[24]; idstr(x, "category_id", cid, sizeof cid); it->cat = cat_index(I->ids, I->nc, cid);
  const char *ic = js_str(x, series ? "cover" : "stream_icon", ""); if (!strncmp(ic, "http", 4)) it->icon = strdup(ic);
  it->added = jnum(x, series ? "last_modified" : "added"); it->rating = (float)js_num(x, "rating_5based", 0) * 2; if (!(it->rating > 0)) { const char *r = js_str(x, "rating", ""); it->rating = (float)atof(r); }
  copy(it->ext, sizeof it->ext, js_str(x, "container_extension", "mp4")); if (!it->ext[0]) copy(it->ext, sizeof it->ext, "mp4");
  { const char *rd = js_str(x, series ? "releaseDate" : "year", ""); int y = atoi(rd); if (y < 1900) { const char *p = strrchr(it->name, '('); if (p) y = atoi(p + 1); } it->year = y >= 1900 && y < 2100 ? y : 0; }
  I->n++; }
static int read_items(const char *base, const Src *s, const char *action, int series, char (*ids)[24], int nc, VItem **out) {
  char url[2048], ue[400], pe[400]; enc(s->user, ue, sizeof ue); enc(s->pass, pe, sizeof pe); snprintf(url, sizeof url, "%s/player_api.php?username=%s&password=%s&action=%s", base, ue, pe, action);
  Items I = { 0 }; I.series = series; I.ids = ids; I.nc = nc; Split x = { 0 }; x.each = item_one; x.ud = &I;
  int code = net_stream_sync(url, 300000, split_sink, &x); free(x.b);
  fprintf(stderr, "[iptv] %s: %s HTTP %d, %d titles%s\n", s->name, action, code, I.n, x.bad ? " (an entry too big: stopped)" : "");
  if (I.n) qsort(I.v, (size_t)I.n, sizeof(VItem), vitem_cmp); *out = I.v; return I.n; }
static void fetch_vod(const Src *list, int n) { /* (the worker, after the channels) */
  VSrc nv[MAXSRC]; int cnt = 0; memset(nv, 0, sizeof nv);
  for (int i = 0; i < n && cnt < MAXSRC; i++) { const Src *s = &list[i]; if (!s->on || strcmp(s->kind, "xtream")) continue; VSrc *v = &nv[cnt];
    copy(v->id, sizeof v->id, s->id); copy(v->name, sizeof v->name, s->name); xt_base(s->url, v->base, sizeof v->base); copy(v->user, sizeof v->user, s->user); copy(v->pass, sizeof v->pass, s->pass);
    char (*mi)[24] = NULL, (*si)[24] = NULL;
    v->nmc = read_cats(v->base, s, "get_vod_categories", &v->mc, &mi); v->nmv = read_items(v->base, s, "get_vod_streams", 0, mi, v->nmc, &v->mv);
    v->nsc = read_cats(v->base, s, "get_series_categories", &v->sc, &si); v->nsv = read_items(v->base, s, "get_series", 1, si, v->nsc, &v->sv);
    free(mi); free(si); fprintf(stderr, "[iptv] %s: %d films, %d series\n", s->name, v->nmv, v->nsv);
    if (v->nmv || v->nsv) cnt++; else vsrc_free(v); }
  pthread_mutex_lock(&VM); if (vReady) for (int i = 0; i < nVN; i++) vsrc_free(&VN[i]); memcpy(VN, nv, sizeof nv); nVN = cnt; vReady = 1; pthread_mutex_unlock(&VM); }
static void vod_take(void) { /* main thread: the new set in, the old one freed */
  pthread_mutex_lock(&VM); if (vReady) { for (int i = 0; i < nV; i++) vsrc_free(&V[i]); memcpy(V, VN, sizeof VN); nV = nVN; nVN = 0; memset(VN, 0, sizeof VN); vReady = 0; vgen++; } pthread_mutex_unlock(&VM); }
unsigned iptv_vod_gen(void) { return vgen; }
int iptv_vod_any(void) { pthread_mutex_lock(&VM); int n = nV; pthread_mutex_unlock(&VM); return n > 0; }

/* ---- the addon's answers (any thread: the server's) ---- */
static void urldec(char *s) { char *w = s; for (char *r = s; *r; r++) { if (*r == '%' && isxdigit((unsigned char)r[1]) && isxdigit((unsigned char)r[2])) { char h[3] = { r[1], r[2], 0 }; *w++ = (char)strtol(h, NULL, 16); r += 2; } else if (*r == '+') *w++ = ' '; else *w++ = *r; } *w = 0; }
static void extra_get(const char *extra, const char *k, char *out, size_t cap) { out[0] = 0; size_t kl = strlen(k); for (const char *p = extra; p && *p; ) { const char *e = strchr(p, '&'); size_t n = e ? (size_t)(e - p) : strlen(p);
    if (n > kl && !strncmp(p, k, kl) && p[kl] == '=') { size_t m = n - kl - 1; if (m >= cap) m = cap - 1; memcpy(out, p + kl + 1, m); out[m] = 0; urldec(out); return; } p = e ? e + 1 : NULL; } }
static const VSrc *vsrc(const char *id) { for (int i = 0; i < nV; i++) if (!strcmp(V[i].id, id)) return &V[i]; return NULL; }
static cJSON *catalog_def(const VSrc *v, int series) {
  cJSON *c = cJSON_CreateObject(); char id[32], nm[120]; snprintf(id, sizeof id, "%c.%s", series ? 's' : 'm', v->id); snprintf(nm, sizeof nm, "%s", v->name);
  cJSON_AddStringToObject(c, "type", series ? "series" : "movie"); cJSON_AddStringToObject(c, "id", id); cJSON_AddStringToObject(c, "name", nm);
  cJSON *ex = cJSON_AddArrayToObject(c, "extra"); cJSON *g = cJSON_CreateObject(); cJSON_AddStringToObject(g, "name", "genre"); cJSON *op = cJSON_AddArrayToObject(g, "options");
  int nc = series ? v->nsc : v->nmc; for (int i = 0; i < nc; i++) cJSON_AddItemToArray(op, cJSON_CreateString(series ? v->sc[i] : v->mc[i])); cJSON_AddItemToArray(ex, g);
  cJSON *s = cJSON_CreateObject(); cJSON_AddStringToObject(s, "name", "search"); cJSON_AddItemToArray(ex, s);
  cJSON *k = cJSON_CreateObject(); cJSON_AddStringToObject(k, "name", "skip"); cJSON_AddItemToArray(ex, k);
  cJSON_AddItemToArray(cJSON_AddArrayToObject(c, "extraSupported"), cJSON_CreateString("genre")); return c; }
static cJSON *manifest(void) { /* (VM held) */
  cJSON *m = cJSON_CreateObject(); cJSON_AddStringToObject(m, "id", "mx.lumatv.iptv"); cJSON_AddStringToObject(m, "version", "1.0.0"); cJSON_AddStringToObject(m, "name", "IPTV");
  cJSON_AddStringToObject(m, "description", "Luma: the films and series of your Xtream accounts (on this device only)");
  cJSON *r = cJSON_AddArrayToObject(m, "resources"); cJSON_AddItemToArray(r, cJSON_CreateString("catalog")); cJSON_AddItemToArray(r, cJSON_CreateString("meta")); cJSON_AddItemToArray(r, cJSON_CreateString("stream"));
  cJSON *t = cJSON_AddArrayToObject(m, "types"); cJSON_AddItemToArray(t, cJSON_CreateString("movie")); cJSON_AddItemToArray(t, cJSON_CreateString("series"));
  cJSON_AddItemToArray(cJSON_AddArrayToObject(m, "idPrefixes"), cJSON_CreateString("iptvx:"));
  cJSON *cs = cJSON_AddArrayToObject(m, "catalogs"); for (int i = 0; i < nV; i++) { if (V[i].nmv) cJSON_AddItemToArray(cs, catalog_def(&V[i], 0)); if (V[i].nsv) cJSON_AddItemToArray(cs, catalog_def(&V[i], 1)); }
  return m; }
static int has_ci(const char *h, const char *n) { if (!*n) return 1; size_t nl = strlen(n); for (; *h; h++) if (!strncasecmp(h, n, nl)) return 1; return 0; }
static cJSON *catalog(const char *type, const char *cid, const char *extra) { /* (VM held) */
  int series = !strcmp(type, "series"); if (strlen(cid) < 3 || cid[1] != '.') return NULL; const VSrc *v = vsrc(cid + 2); cJSON *o = cJSON_CreateObject(); cJSON *ms = cJSON_AddArrayToObject(o, "metas"); if (!v) return o;
  char g[120], q[200], sk[16]; extra_get(extra, "genre", g, sizeof g); extra_get(extra, "search", q, sizeof q); extra_get(extra, "skip", sk, sizeof sk); int skip = atoi(sk);
  int gc = -1; if (g[0]) { int nc = series ? v->nsc : v->nmc; for (int i = 0; i < nc; i++) if (!strcmp(series ? v->sc[i] : v->mc[i], g)) { gc = i; break; } if (gc < 0) return o; }
  const VItem *it = series ? v->sv : v->mv; int n = series ? v->nsv : v->nmv, seen = 0, out = 0;
  for (int i = 0; i < n && out < 100; i++) { if (gc >= 0 && it[i].cat != gc) continue; if (q[0] && !has_ci(it[i].name, q)) continue; if (seen++ < skip) continue;
    cJSON *e = cJSON_CreateObject(); char id[64]; snprintf(id, sizeof id, "iptvx:%s:%c%d", v->id, series ? 's' : 'm', it[i].id);
    cJSON_AddStringToObject(e, "id", id); cJSON_AddStringToObject(e, "type", series ? "series" : "movie"); cJSON_AddStringToObject(e, "name", it[i].name);
    if (it[i].icon) cJSON_AddStringToObject(e, "poster", it[i].icon); cJSON_AddStringToObject(e, "posterShape", "poster");
    if (it[i].year) { char y[8]; snprintf(y, sizeof y, "%d", it[i].year); cJSON_AddStringToObject(e, "releaseInfo", y); }
    if (it[i].rating > 0) { char r[8]; snprintf(r, sizeof r, "%.1f", it[i].rating); cJSON_AddStringToObject(e, "imdbRating", r); }
    cJSON_AddItemToArray(ms, e); out++; }
  return o; }
/* a title's details, read from the account when asked (the last 24 kept) */
typedef struct { char key[64]; cJSON *j; } Info; static Info IC[24]; static int icNext;
static cJSON *info_get(const char *base, const char *user, const char *pass, int series, int id) { /* (VM not held while it reads) */
  char key[64]; snprintf(key, sizeof key, "%s|%c%d", base, series ? 's' : 'm', id);
  pthread_mutex_lock(&VM); for (int i = 0; i < 24; i++) if (IC[i].j && !strcmp(IC[i].key, key)) { cJSON *d = cJSON_Duplicate(IC[i].j, 1); pthread_mutex_unlock(&VM); return d; } pthread_mutex_unlock(&VM);
  char act[64]; snprintf(act, sizeof act, "%s&%s=%d", series ? "get_series_info" : "get_vod_info", series ? "series_id" : "vod_id", id); int code; Src s; memset(&s, 0, sizeof s); copy(s.user, sizeof s.user, user); copy(s.pass, sizeof s.pass, pass);
  cJSON *j = xt_get(base, s.user, s.pass, act, 16u << 20, &code); if (!cJSON_IsObject(j)) { cJSON_Delete(j); return NULL; }
  pthread_mutex_lock(&VM); Info *c = &IC[icNext++ % 24]; cJSON_Delete(c->j); copy(c->key, sizeof c->key, key); c->j = cJSON_Duplicate(j, 1); pthread_mutex_unlock(&VM); return j; }
static void add_list(cJSON *o, const char *k, const char *csv) { if (!csv || !*csv) return; cJSON *a = cJSON_AddArrayToObject(o, k); char b[1024]; copy(b, sizeof b, csv); for (char *t = strtok(b, ",/"); t; t = strtok(NULL, ",/")) { trim(t); if (*t && cJSON_GetArraySize(a) < 12) cJSON_AddItemToArray(a, cJSON_CreateString(t)); } }
static const char *first_str(const cJSON *o, const char *k) { const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k); if (cJSON_IsArray(v)) v = cJSON_GetArrayItem(v, 0); return cJSON_IsString(v) && v->valuestring && v->valuestring[0] ? v->valuestring : NULL; }
static void iso_day(const char *d, char *out, size_t cap) { int y = 0, m = 1, dd = 1; out[0] = 0; if (d && sscanf(d, "%d-%d-%d", &y, &m, &dd) >= 1 && y > 1900) snprintf(out, cap, "%04d-%02d-%02dT00:00:00.000Z", y, m < 1 ? 1 : m, dd < 1 ? 1 : dd); }
static int parse_vid(const char *id, char *src, size_t scap, char *kind, int *n, int *season, int *ep) { /* iptvx:<src>:m123 / s45 / s45:1:2 */
  if (strncmp(id, "iptvx:", 6)) return 0; const char *p = id + 6, *c = strchr(p, ':'); if (!c || (size_t)(c - p) >= scap) return 0; memcpy(src, p, (size_t)(c - p)); src[c - p] = 0;
  *kind = c[1]; *season = *ep = -1; if (sscanf(c + 2, "%d:%d:%d", n, season, ep) < 1) return 0; return *kind == 'm' || *kind == 's'; }
static cJSON *meta(const char *type, const char *id) {
  char src[16], kind; int n, se, ep; if (!parse_vid(id, src, sizeof src, &kind, &n, &se, &ep)) return NULL;
  char base[1024], user[128], pass[128], icon[600] = "", name[120] = "", yr[8] = ""; float rating = 0;
  pthread_mutex_lock(&VM); const VSrc *v = vsrc(src); if (!v) { pthread_mutex_unlock(&VM); return NULL; } copy(base, sizeof base, v->base); copy(user, sizeof user, v->user); copy(pass, sizeof pass, v->pass);
  { const VItem *it = kind == 's' ? v->sv : v->mv; int cnt = kind == 's' ? v->nsv : v->nmv; for (int i = 0; i < cnt; i++) if (it[i].id == n) { copy(name, sizeof name, it[i].name); if (it[i].icon) copy(icon, sizeof icon, it[i].icon); if (it[i].year) snprintf(yr, sizeof yr, "%d", it[i].year); rating = it[i].rating; break; } }
  pthread_mutex_unlock(&VM);
  cJSON *j = info_get(base, user, pass, kind == 's', n); const cJSON *in = js_obj(j, "info");
  cJSON *o = cJSON_CreateObject(), *m = cJSON_AddObjectToObject(o, "meta"); char mid[64]; snprintf(mid, sizeof mid, "iptvx:%s:%c%d", src, kind, n);
  cJSON_AddStringToObject(m, "id", mid); cJSON_AddStringToObject(m, "type", kind == 's' ? "series" : "movie");
  const char *nm = js_str(in, "name", ""); if (!*nm) nm = js_str(js_obj(j, "movie_data"), "name", ""); cJSON_AddStringToObject(m, "name", *nm ? nm : name);
  const char *pos = js_str(in, kind == 's' ? "cover" : "movie_image", ""); if (!*pos) pos = js_str(in, "cover_big", ""); if (!*pos) pos = icon; if (*pos) cJSON_AddStringToObject(m, "poster", pos);
  const char *bg = first_str(in, "backdrop_path"); if (bg) cJSON_AddStringToObject(m, "background", bg); else if (*pos) cJSON_AddStringToObject(m, "background", pos);
  const char *pl = js_str(in, "plot", ""); if (!*pl) pl = js_str(in, "description", ""); if (*pl) cJSON_AddStringToObject(m, "description", pl);
  const char *rd = js_str(in, kind == 's' ? "releaseDate" : "releasedate", ""); if (!*rd) rd = js_str(in, "release_date", ""); { int y = atoi(rd); if (y > 1900) snprintf(yr, sizeof yr, "%d", y); }
  if (yr[0]) cJSON_AddStringToObject(m, "releaseInfo", yr); { char iso[40]; iso_day(rd, iso, sizeof iso); if (iso[0]) cJSON_AddStringToObject(m, "released", iso); }
  { double r = js_num(in, "rating", 0); if (!(r > 0)) r = atof(js_str(in, "rating", "")); if (!(r > 0)) r = rating; if (r > 0) { char rs[8]; snprintf(rs, sizeof rs, "%.1f", r > 10 ? r / 10 : r); cJSON_AddStringToObject(m, "imdbRating", rs); } }
  add_list(m, "genres", js_str(in, "genre", "")); add_list(m, "cast", js_str(in, "cast", js_str(in, "actors", ""))); add_list(m, "director", js_str(in, "director", ""));
  { const char *du = js_str(in, "duration", ""); int secs = (int)js_num(in, "duration_secs", 0); char rt[24] = ""; if (secs > 0) snprintf(rt, sizeof rt, "%d min", secs / 60); else if (*du) { int h = 0, mi = 0; if (sscanf(du, "%d:%d", &h, &mi) == 2) snprintf(rt, sizeof rt, "%d min", h * 60 + mi); } if (rt[0]) cJSON_AddStringToObject(m, "runtime", rt); }
  { const char *yt = js_str(in, "youtube_trailer", ""); if (*yt) { cJSON *tr = cJSON_AddArrayToObject(m, "trailers"); cJSON *t = cJSON_CreateObject(); cJSON_AddStringToObject(t, "source", yt); cJSON_AddStringToObject(t, "type", "Trailer"); cJSON_AddItemToArray(tr, t); } }
  if (kind == 's') { cJSON *vids = cJSON_AddArrayToObject(m, "videos"); const cJSON *eps = js_obj(j, "episodes"), *sn;
    if (eps) cJSON_ArrayForEach(sn, eps) { const cJSON *e; int sea = atoi(sn->string ? sn->string : "0"); cJSON_ArrayForEach(e, sn) {
        int en = (int)jnum(e, "episode_num"); int es = (int)jnum(e, "season"); if (es <= 0) es = sea; if (en <= 0) continue; const cJSON *ei = js_obj(e, "info");
        cJSON *vv = cJSON_CreateObject(); char vid[96]; snprintf(vid, sizeof vid, "%s:%d:%d", mid, es, en); cJSON_AddStringToObject(vv, "id", vid);
        const char *et = js_str(e, "title", ""); char tt[160]; if (*et) copy(tt, sizeof tt, et); else snprintf(tt, sizeof tt, "%s %d", T("Episode"), en); cJSON_AddStringToObject(vv, "title", tt); cJSON_AddStringToObject(vv, "name", tt);
        cJSON_AddNumberToObject(vv, "season", es); cJSON_AddNumberToObject(vv, "episode", en);
        const char *th = js_str(ei, "movie_image", ""); if (*th) cJSON_AddStringToObject(vv, "thumbnail", th); const char *ov = js_str(ei, "plot", ""); if (*ov) cJSON_AddStringToObject(vv, "overview", ov);
        { char iso[40]; iso_day(js_str(ei, "releasedate", js_str(ei, "air_date", "")), iso, sizeof iso); if (!iso[0] && rd[0]) iso_day(rd, iso, sizeof iso); if (iso[0]) cJSON_AddStringToObject(vv, "released", iso); }
        cJSON_AddItemToArray(vids, vv); } } }
  cJSON_Delete(j); return o; }
static cJSON *streams(const char *type, const char *id) { (void)type;
  char src[16], kind; int n, se, ep; cJSON *o = cJSON_CreateObject(), *sa = cJSON_AddArrayToObject(o, "streams"); if (!parse_vid(id, src, sizeof src, &kind, &n, &se, &ep)) return o;
  char base[1024], user[128], pass[128], ext[8] = "mp4", sname[64]; int epid = 0;
  pthread_mutex_lock(&VM); const VSrc *v = vsrc(src); if (!v) { pthread_mutex_unlock(&VM); return o; } copy(base, sizeof base, v->base); copy(user, sizeof user, v->user); copy(pass, sizeof pass, v->pass); copy(sname, sizeof sname, v->name);
  if (kind == 'm') for (int i = 0; i < v->nmv; i++) if (v->mv[i].id == n) { copy(ext, sizeof ext, v->mv[i].ext); break; }
  pthread_mutex_unlock(&VM);
  if (kind == 's') { if (se < 0 || ep < 0) return o; cJSON *j = info_get(base, user, pass, 1, n); const cJSON *eps = js_obj(j, "episodes"), *sn, *e;
    if (eps) cJSON_ArrayForEach(sn, eps) cJSON_ArrayForEach(e, sn) { int es = (int)jnum(e, "season"); if (es <= 0) es = atoi(sn->string ? sn->string : "0"); if (es == se && (int)jnum(e, "episode_num") == ep) { epid = (int)jnum(e, "id"); copy(ext, sizeof ext, js_str(e, "container_extension", "mp4")); } }
    cJSON_Delete(j); if (epid <= 0) return o; }
  char ue[400], pe[400], url[2048]; enc(user, ue, sizeof ue); enc(pass, pe, sizeof pe);
  snprintf(url, sizeof url, "%s/%s/%s/%s/%d.%s", base, kind == 's' ? "series" : "movie", ue, pe, kind == 's' ? epid : n, ext);
  cJSON *s = cJSON_CreateObject(); cJSON_AddStringToObject(s, "name", "IPTV"); char tl[160]; snprintf(tl, sizeof tl, "%s\n%s", sname, ext); cJSON_AddStringToObject(s, "title", tl); cJSON_AddStringToObject(s, "url", url);
  cJSON *bh = cJSON_AddObjectToObject(s, "behaviorHints"); cJSON_AddBoolToObject(bh, "notWebReady", 1); cJSON_AddItemToArray(sa, s); return o; }
/* path: after "/iptv/addon": /manifest.json, /catalog/<type>/<id>[/<extra>].json, /meta/<type>/<id>.json, /stream/<type>/<id>.json */
char *iptv_addon_http(const char *path) {
  char p[2048]; copy(p, sizeof p, path); size_t L = strlen(p); if (L > 5 && !strcmp(p + L - 5, ".json")) p[L - 5] = 0; else return NULL;
  char *seg[5] = { 0 }; int ns = 0; for (char *t = strtok(p, "/"); t && ns < 5; t = strtok(NULL, "/")) seg[ns++] = t;
  cJSON *r = NULL;
  if (ns == 1 && !strcmp(seg[0], "manifest")) { pthread_mutex_lock(&VM); r = manifest(); pthread_mutex_unlock(&VM); }
  else if (ns >= 3 && !strcmp(seg[0], "catalog")) { urldec(seg[2]); pthread_mutex_lock(&VM); r = catalog(seg[1], seg[2], ns >= 4 ? seg[3] : ""); pthread_mutex_unlock(&VM); }
  else if (ns == 3 && !strcmp(seg[0], "meta")) { urldec(seg[2]); r = meta(seg[1], seg[2]); }
  else if (ns == 3 && !strcmp(seg[0], "stream")) { urldec(seg[2]); r = streams(seg[1], seg[2]); }
  if (!r) return NULL; char *s = cJSON_PrintUnformatted(r); cJSON_Delete(r); return s; }
/* the addon as the app's list holds it (main thread): NULL while no account has films or series */
cJSON *iptv_addon_entry(unsigned *gen) {
  static cJSON *entry; static unsigned eg = 0;
  if (gen) *gen = vgen; if (!nV) { cJSON_Delete(entry); entry = NULL; return NULL; }
  char u[300]; if (!httpd_url_local("/iptv/addon/manifest.json", u, sizeof u)) return entry; /* (httpd_url_local keeps the server on) */
  if (entry && eg == vgen && !strcmp(js_str(entry, "transportUrl", ""), u)) return entry;
  cJSON_Delete(entry); entry = cJSON_CreateObject(); cJSON_AddStringToObject(entry, "transportUrl", u); cJSON_AddStringToObject(entry, "transportName", "http");
  pthread_mutex_lock(&VM); cJSON_AddItemToObject(entry, "manifest", manifest()); pthread_mutex_unlock(&VM);
  cJSON *f = cJSON_AddObjectToObject(entry, "flags"); cJSON_AddBoolToObject(f, "official", 0); cJSON_AddBoolToObject(f, "protected", 1); cJSON_AddBoolToObject(f, "lumaLocal", 1);
  eg = vgen; return entry; }

/* ---- the lists sent from a phone to a TV (core/cast.c): every source, its password too, over the home network only ---- */
cJSON *iptv_export(void) {
  cJSON *a = cJSON_CreateArray(); pthread_mutex_lock(&SM);
  for (int i = 0; i < nS; i++) { cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "kind", S[i].kind); cJSON_AddStringToObject(o, "name", S[i].name); cJSON_AddStringToObject(o, "url", S[i].url);
    cJSON_AddStringToObject(o, "user", S[i].user); cJSON_AddStringToObject(o, "pass", S[i].pass); cJSON_AddStringToObject(o, "epg", S[i].epg); cJSON_AddItemToArray(a, o); }
  pthread_mutex_unlock(&SM); return a; }
int iptv_import(const cJSON *lists) { int n = 0; const cJSON *o; cJSON_ArrayForEach(o, lists) n += iptv_add(js_str(o, "kind", "m3u"), js_str(o, "name", ""), js_str(o, "url", ""), js_str(o, "user", ""), js_str(o, "pass", ""), js_str(o, "epg", ""));
  fprintf(stderr, "[iptv] %d lists came from a phone\n", n); return n; }
static volatile int sendAsk; static int sendResult = -1; /* the phone page's "send to the TV": asked on the server's thread, done on the main one */
__attribute__((weak)) int cast_send_iptv(void) { return -1; } /* (the phone's cast link sends them; elsewhere: nothing to send to) */
int iptv_send_to_tv(void) { pthread_mutex_lock(&SM); sendAsk = 1; sendResult = -1; pthread_mutex_unlock(&SM);
  for (int i = 0; i < 40; i++) { struct timespec d = { 0, 50000000 }; nanosleep(&d, NULL); pthread_mutex_lock(&SM); int r = sendResult; pthread_mutex_unlock(&SM); if (r >= 0) return r; } return 0; }
static void send_tick(void) { pthread_mutex_lock(&SM); int a = sendAsk; sendAsk = 0; pthread_mutex_unlock(&SM); if (!a) return; int r = cast_send_iptv(); pthread_mutex_lock(&SM); sendResult = r > 0 ? 1 : 0; pthread_mutex_unlock(&SM); }
