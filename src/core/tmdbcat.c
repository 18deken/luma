/* Luma's own catalog: TMDB, built in (no addon to install). It is served to the app's addon machinery as a local
   addon (core/httpd.c, "/cat/..."), kept in this device's addon list only (core/stremio.c: sb_addons_put_local), so
   Home's rows, Discover with its genres, Search and the title pages all work as for any addon:

   - catalogs: Trending, Popular, Top rated and New, for films and for series (Popular and Top rated by genre too),
     a search per type, and "similar" (a title's recommendations) for the Similar page;
   - meta: a title's page (description, cast, director, trailer, logo, backdrop; a series' seasons and episodes);
   - every title by its IMDb id (TMDB's external ids), as the stream addons, the library and the account know it.

   Everything is in the app's language (TMDB's translation, its original where there is none). The answers are
   built on the server's threads; TMDB is asked with the app's key (core/tmdb.c). */
#include "core/tmdbcat.h"
#include "core/tmdb.h"
#include "core/httpd.h"
#include "core/net.h"
#include "core/i18n.h"
#include "core/json.h"
#include "core/stremio.h"
#include "core/app.h"
#include "cJSON.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>

#define IMG "https://image.tmdb.org/t/p/"
static pthread_mutex_t M = PTHREAD_MUTEX_INITIALIZER;
static char lang[16] = "en-US", lang2[8] = "en", region[8] = "US"; /* (the app's language, taken on the main thread) */
static void cpy(char *d, size_t cap, const char *s) { if (!cap) return; snprintf(d, cap, "%s", s ? s : ""); }

/* ---- TMDB, blocking (the server's threads) ---- */
static cJSON *get(const char *path) {
  char url[2048], hdr[480]; if (!tmdb_call_any(path, url, sizeof url, hdr, sizeof hdr)) return NULL;
  for (int tries = 0; tries < 2; tries++) { size_t len = 0; int st = 0; unsigned char *b = net_fetch_sync_hdr(url, hdr[0] ? hdr : NULL, &len, &st, 15000);
    if (st == 429 && !tries) { free(b); struct timespec d = { 1, 0 }; nanosleep(&d, NULL); continue; } /* (TMDB's rate limit: once more after a second) */
    cJSON *j = b && st == 200 ? cJSON_Parse((const char *)b) : NULL; free(b); return j; }
  return NULL; }
static void lang_of(char *l, size_t lc, char *l2, size_t l2c) { pthread_mutex_lock(&M); cpy(l, lc, lang); cpy(l2, l2c, lang2); pthread_mutex_unlock(&M); }
static void urlenc(const char *s, char *out, size_t cap) { static const char *H = "0123456789ABCDEF"; size_t o = 0;
  for (; *s && o + 4 < cap; s++) { unsigned char c = (unsigned char)*s; if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out[o++] = (char)c; else { out[o++] = '%'; out[o++] = H[c >> 4]; out[o++] = H[c & 15]; } }
  out[o] = 0; }
static void urldec(char *s) { char *w = s; for (char *r = s; *r; r++) { if (*r == '%' && isxdigit((unsigned char)r[1]) && isxdigit((unsigned char)r[2])) { char h[3] = { r[1], r[2], 0 }; *w++ = (char)strtol(h, NULL, 16); r += 2; } else if (*r == '+') *w++ = ' '; else *w++ = *r; } *w = 0; }
static void extra_get(const char *extra, const char *k, char *out, size_t cap) { out[0] = 0; size_t kl = strlen(k);
  for (const char *p = extra; p && *p; ) { const char *e = strchr(p, '&'); size_t n = e ? (size_t)(e - p) : strlen(p);
    if (n > kl && !strncmp(p, k, kl) && p[kl] == '=') { size_t m = n - kl - 1; if (m >= cap) m = cap - 1; memcpy(out, p + kl + 1, m); out[m] = 0; urldec(out); return; } p = e ? e + 1 : NULL; } }

/* ---- TMDB id <-> IMDb id, kept (both ways) ---- */
#define NMAP 16384
typedef struct { int tmdb; char tv; char imdb[16]; } MapE;
static MapE MP[NMAP];
static unsigned mh(int id, int tv) { return ((unsigned)id * 2654435761u ^ (unsigned)tv) % NMAP; }
static int map_get(int id, int tv, char *out, size_t cap) { pthread_mutex_lock(&M); MapE *e = &MP[mh(id, tv)]; int ok = e->tmdb == id && e->tv == tv; if (ok) cpy(out, cap, e->imdb); pthread_mutex_unlock(&M); return ok; }
static void map_put(int id, int tv, const char *imdb) { pthread_mutex_lock(&M); MapE *e = &MP[mh(id, tv)]; e->tmdb = id; e->tv = (char)tv; cpy(e->imdb, sizeof e->imdb, imdb); pthread_mutex_unlock(&M); }
static int imdb_ok(const char *s) { if (!s || strncmp(s, "tt", 2)) return 0; size_t n = 0; for (const char *p = s + 2; *p; p++, n++) if (!isdigit((unsigned char)*p)) return 0; return n >= 5 && n <= 10; }
/* a list's IMDb ids, several at a time (TMDB's lists carry only their own ids) */
typedef struct { const int *ids; char (*out)[16]; int n, tv, next; pthread_mutex_t m; } Res;
static void *res_worker(void *a) { Res *r = a;
  for (;;) { pthread_mutex_lock(&r->m); int i = r->next++; pthread_mutex_unlock(&r->m); if (i >= r->n) break;
    r->out[i][0] = 0; if (map_get(r->ids[i], r->tv, r->out[i], 16)) continue;
    char p[96]; snprintf(p, sizeof p, "/%s/%d/external_ids", r->tv ? "tv" : "movie", r->ids[i]); cJSON *j = get(p); const char *im = js_str(j, "imdb_id", "");
    if (imdb_ok(im)) { cpy(r->out[i], 16, im); map_put(r->ids[i], r->tv, im); } else if (j) map_put(r->ids[i], r->tv, "-"); /* (none: kept as none) */
    cJSON_Delete(j); }
  return NULL; }
static void resolve(const int *ids, int n, int tv, char (*out)[16]) {
  Res r; memset(&r, 0, sizeof r); r.ids = ids; r.out = out; r.n = n; r.tv = tv; pthread_mutex_init(&r.m, NULL);
  int nt = n < 8 ? n : 8; pthread_t t[8]; int ok[8] = { 0 };
  for (int i = 0; i < nt; i++) ok[i] = !pthread_create(&t[i], NULL, res_worker, &r);
  int any = 0; for (int i = 0; i < nt; i++) if (ok[i]) { pthread_join(t[i], NULL); any = 1; }
  if (!any) res_worker(&r);
  pthread_mutex_destroy(&r.m);
  for (int i = 0; i < n; i++) if (!strcmp(out[i], "-")) out[i][0] = 0; }
/* "tmdb:123": a title TMDB knows without an IMDb id (new ones often): its own id */
static int tmdb_id_of(const char *s) { if (!s || strncmp(s, "tmdb:", 5)) return 0; int n = atoi(s + 5); return n > 0 ? n : 0; }
static int title_ok(const char *s) { return imdb_ok(s) || tmdb_id_of(s) > 0; }
/* an IMDb id's TMDB id (find) */
static int find_tmdb(const char *imdb, int tv) {
  char p[96]; snprintf(p, sizeof p, "/find/%s?external_source=imdb_id", imdb); cJSON *j = get(p); if (!j) return 0;
  const cJSON *a = js_arr(j, tv ? "tv_results" : "movie_results"); int id = a && cJSON_GetArraySize(a) ? (int)js_num(cJSON_GetArrayItem(a, 0), "id", 0) : 0;
  cJSON_Delete(j); if (id > 0) map_put(id, tv, imdb); return id; }

/* ---- genres (asked once per language) ---- */
typedef struct { int id; char name[48]; } Genre;
static Genre GM[40], GT[40]; static int nGM, nGT; static char gLang[16]; static int gReady, gBusy;
static int fetch_genres(const char *l, Genre *g, int tv) {
  char p[96]; snprintf(p, sizeof p, "/genre/%s/list?language=%s", tv ? "tv" : "movie", l); cJSON *j = get(p); const cJSON *a = js_arr(j, "genres"), *x; int n = 0;
  if (a) cJSON_ArrayForEach(x, a) { if (n >= 40) break; const char *nm = js_str(x, "name", ""); if (!*nm) continue; g[n].id = (int)js_num(x, "id", 0); cpy(g[n].name, sizeof g[n].name, nm); if (g[n].name[0] >= 'a' && g[n].name[0] <= 'z') g[n].name[0] -= 32; n++; }
  cJSON_Delete(j); return n; }
static void *genre_worker(void *a) { (void)a; char l[16], l2[8]; lang_of(l, sizeof l, l2, sizeof l2);
  Genre m[40], t[40]; int nm = fetch_genres(l, m, 0), nt = fetch_genres(l, t, 1);
  pthread_mutex_lock(&M); if (nm) { memcpy(GM, m, sizeof m); nGM = nm; } if (nt) { memcpy(GT, t, sizeof t); nGT = nt; } if (nm && nt) { cpy(gLang, sizeof gLang, l); gReady++; } gBusy = 0; pthread_mutex_unlock(&M);
  fprintf(stderr, "[tmdbcat] genres in %s: %d films, %d series\n", l, nm, nt); return NULL; }
static int genre_id(int tv, const char *name) { int id = 0; pthread_mutex_lock(&M); const Genre *g = tv ? GT : GM; int n = tv ? nGT : nGM; for (int i = 0; i < n; i++) if (!strcasecmp(g[i].name, name)) id = g[i].id; pthread_mutex_unlock(&M); return id; }
static const char *genre_name(int tv, int id, char *out, size_t cap) { out[0] = 0; pthread_mutex_lock(&M); const Genre *g = tv ? GT : GM; int n = tv ? nGT : nGM; for (int i = 0; i < n; i++) if (g[i].id == id) cpy(out, cap, g[i].name); pthread_mutex_unlock(&M); return out; }

/* ---- the manifest ---- */
static const char *const CATS[] = { "tmdb.trending", "tmdb.popular", "tmdb.top", "tmdb.new" };
static const char *cat_name(int i, int tv) { switch (i) { case 0: return T("Trending"); case 1: return T("Popular"); case 2: return T("Top rated"); default: return tv ? T("On the air") : T("New releases"); } }
static cJSON *catalog_def(const char *type, const char *id, const char *name, int genres, int req) {
  cJSON *c = cJSON_CreateObject(); cJSON_AddStringToObject(c, "type", type); cJSON_AddStringToObject(c, "id", id); cJSON_AddStringToObject(c, "name", name);
  cJSON *ex = cJSON_AddArrayToObject(c, "extra"); int tv = !strcmp(type, "series");
  if (genres) { cJSON *g = cJSON_CreateObject(); cJSON_AddStringToObject(g, "name", "genre"); cJSON *op = cJSON_AddArrayToObject(g, "options");
    pthread_mutex_lock(&M); const Genre *G = tv ? GT : GM; int n = tv ? nGT : nGM; for (int i = 0; i < n; i++) cJSON_AddItemToArray(op, cJSON_CreateString(G[i].name)); pthread_mutex_unlock(&M); cJSON_AddItemToArray(ex, g); }
  if (req) { cJSON *s = cJSON_CreateObject(); cJSON_AddStringToObject(s, "name", req == 1 ? "search" : "similar"); cJSON_AddBoolToObject(s, "isRequired", 1); cJSON_AddItemToArray(ex, s); }
  else { cJSON *k = cJSON_CreateObject(); cJSON_AddStringToObject(k, "name", "skip"); cJSON_AddItemToArray(ex, k); }
  return c; }
static cJSON *manifest(void) {
  cJSON *m = cJSON_CreateObject(); cJSON_AddStringToObject(m, "id", "mx.lumatv.tmdb"); cJSON_AddStringToObject(m, "version", "1.0.0"); cJSON_AddStringToObject(m, "name", "TMDB");
  cJSON_AddStringToObject(m, "description", "Luma: films and series from TMDB");
  cJSON *r = cJSON_AddArrayToObject(m, "resources"); cJSON_AddItemToArray(r, cJSON_CreateString("catalog")); cJSON_AddItemToArray(r, cJSON_CreateString("meta"));
  cJSON *t = cJSON_AddArrayToObject(m, "types"); cJSON_AddItemToArray(t, cJSON_CreateString("movie")); cJSON_AddItemToArray(t, cJSON_CreateString("series"));
  { cJSON *ip = cJSON_AddArrayToObject(m, "idPrefixes"); cJSON_AddItemToArray(ip, cJSON_CreateString("tt")); cJSON_AddItemToArray(ip, cJSON_CreateString("tmdb:")); }
  cJSON *cs = cJSON_AddArrayToObject(m, "catalogs");
  for (int tv = 0; tv < 2; tv++) { const char *ty = tv ? "series" : "movie";
    for (int i = 0; i < 4; i++) cJSON_AddItemToArray(cs, catalog_def(ty, CATS[i], cat_name(i, tv), i == 1 || i == 2, 0)); }
  for (int tv = 0; tv < 2; tv++) cJSON_AddItemToArray(cs, catalog_def(tv ? "series" : "movie", "tmdb.search", T("Search"), 0, 1));
  for (int tv = 0; tv < 2; tv++) cJSON_AddItemToArray(cs, catalog_def(tv ? "series" : "movie", "tmdb.similar", T("Similar"), 0, 2));
  return m; }

/* ---- a list of titles from TMDB, as an addon's metas ---- */
static void year_of(const char *d, char *out, size_t cap) { out[0] = 0; int y = d ? atoi(d) : 0; if (y > 1800) snprintf(out, cap, "%d", y); }
static void add_page(cJSON *metas, const cJSON *res, int tv, int max) {
  int n = res ? cJSON_GetArraySize(res) : 0; if (n > 40) n = 40; if (!n) return;
  int ids[40]; char im[40][16]; const cJSON *x; int k = 0;
  cJSON_ArrayForEach(x, res) { if (k >= n) break; const char *mt = js_str(x, "media_type", ""); int itv = *mt ? !strcmp(mt, "tv") : tv; if (itv != tv) { ids[k++] = 0; continue; } ids[k++] = (int)js_num(x, "id", 0); }
  resolve(ids, n, tv, im);
  k = 0; cJSON_ArrayForEach(x, res) { if (k >= n) break; int i = k++; if (!ids[i] || cJSON_GetArraySize(metas) >= max) continue;
    if (!im[i][0]) snprintf(im[i], sizeof im[i], "tmdb:%d", ids[i]); /* (no IMDb id yet: TMDB's own, so it still shows; its page and the IPTV sources work by it) */
    { int dup = 0; const cJSON *m; cJSON_ArrayForEach(m, metas) if (!strcmp(js_str(m, "id", ""), im[i])) dup = 1; if (dup) continue; }
    cJSON *e = cJSON_CreateObject(); cJSON_AddStringToObject(e, "id", im[i]); cJSON_AddStringToObject(e, "type", tv ? "series" : "movie");
    cJSON_AddStringToObject(e, "name", js_str(x, tv ? "name" : "title", ""));
    const char *pp = js_str(x, "poster_path", ""); if (*pp) { char u[300]; snprintf(u, sizeof u, IMG "w500%s", pp); cJSON_AddStringToObject(e, "poster", u); }
    const char *bp = js_str(x, "backdrop_path", ""); if (*bp) { char u[300]; snprintf(u, sizeof u, IMG "w1280%s", bp); cJSON_AddStringToObject(e, "background", u); }
    cJSON_AddStringToObject(e, "posterShape", "poster");
    const char *ov = js_str(x, "overview", ""); if (*ov) cJSON_AddStringToObject(e, "description", ov);
    char y[8]; year_of(js_str(x, tv ? "first_air_date" : "release_date", ""), y, sizeof y); if (y[0]) cJSON_AddStringToObject(e, "releaseInfo", y);
    double va = js_num(x, "vote_average", 0); if (va > 0) { char r[8]; snprintf(r, sizeof r, "%.1f", va); cJSON_AddStringToObject(e, "imdbRating", r); }
    const cJSON *gi = js_arr(x, "genre_ids"), *g; if (gi && cJSON_GetArraySize(gi)) { cJSON *ga = cJSON_AddArrayToObject(e, "genres"); cJSON_ArrayForEach(g, gi) { char nm[48]; if (cJSON_IsNumber(g) && *genre_name(tv, (int)g->valuedouble, nm, sizeof nm)) cJSON_AddItemToArray(ga, cJSON_CreateString(nm)); } }
    cJSON_AddItemToArray(metas, e); } }
/* a search as people type: the words as they are (TMDB's own search: whole words, any accents and case), both its first
   pages; when that finds little, the last word taken as the start of a word ("you can see every"), and the words with
   one left out at a time (a typo, a word that is not in the title), each list filtered to titles that hold the words */
static void fold(const char *in, char *out, size_t cap) { size_t o = 0; for (const unsigned char *p = (const unsigned char *)in; *p && o + 1 < cap; p++) { unsigned c = *p;
    if (c == 0xc3 && p[1]) { unsigned d = p[1]; p++; const char *m = "aaaaaaaceeeeiiiidnooooo ouuuuyty"; out[o++] = d >= 0xa0 && d <= 0xbf ? m[d - 0xa0] : d >= 0x80 && d <= 0x9f ? (char)tolower((unsigned char)m[d - 0x80]) : ' '; continue; }
    out[o++] = c < 0x80 ? (char)(isalnum(c) ? tolower(c) : ' ') : (char)c; } out[o] = 0; }
static int holds_words(const char *title, const char *q, int lastPrefix) { char t[400], w[400]; fold(title, t, sizeof t); fold(q, w, sizeof w); int nw = 0, ok = 1; char *words[16]; for (char *x = strtok(w, " "); x && nw < 16; x = strtok(NULL, " ")) words[nw++] = x;
  for (int i = 0; i < nw && ok; i++) { size_t L = strlen(words[i]); int found = 0; for (char *p = t; *p && !found; p++) if ((p == t || p[-1] == ' ') && !strncmp(p, words[i], L) && (lastPrefix && i == nw - 1 ? 1 : (p[L] == 0 || p[L] == ' '))) found = 1; ok = found; }
  return ok; }
static void search_add(cJSON *metas, const char *query, int tv, const char *l, int page, const char *must, int lastPrefix) {
  char e[600], p[800]; urlenc(query, e, sizeof e); snprintf(p, sizeof p, "/search/%s?query=%s&language=%s&page=%d&include_adult=false", tv ? "tv" : "movie", e, l, page);
  cJSON *j = get(p); cJSON *res = (cJSON *)js_arr(j, "results");
  if (res && must) for (int i = cJSON_GetArraySize(res) - 1; i >= 0; i--) { const cJSON *x = cJSON_GetArrayItem(res, i); const char *t1 = js_str(x, tv ? "name" : "title", ""), *t2 = js_str(x, tv ? "original_name" : "original_title", ""); if (!holds_words(t1, must, lastPrefix) && !holds_words(t2, must, lastPrefix)) cJSON_DeleteItemFromArray(res, i); }
  add_page(metas, res, tv, 60); cJSON_Delete(j); }
/* IMDb's own suggestions for the words typed: as people type (the start of a word), in any of a title's names (its
   Spanish one too) and with small slips; each one then taken from TMDB by its IMDb id (its name, poster and year in the
   app's language), or as IMDb gives it when TMDB does not know that id */
typedef struct { char tt[16], name[160]; int tv; cJSON *hit; } Sg;
static void *sg_worker(void *a) { Sg *g = a; char p[160], l[16], l2[8]; lang_of(l, sizeof l, l2, sizeof l2); snprintf(p, sizeof p, "/find/%s?external_source=imdb_id&language=%s", g->tt, l);
  cJSON *j = get(p); const cJSON *r = js_arr(j, g->tv ? "tv_results" : "movie_results"); const cJSON *x = r ? cJSON_GetArrayItem(r, 0) : NULL;
  if (x && js_num(x, "id", 0) > 0) { g->hit = cJSON_Duplicate(x, 1); map_put((int)js_num(x, "id", 0), g->tv, g->tt); } cJSON_Delete(j); return NULL; }
static void search_imdb(cJSON *metas, const char *q, int tv) {
  char s[200]; cpy(s, sizeof s, q); for (char *c = s; *c; c++) *c = (char)tolower((unsigned char)*c);
  char first = (s[0] >= 'a' && s[0] <= 'z') || (s[0] >= '0' && s[0] <= '9') ? s[0] : 'x'; char e[600], url[800]; urlenc(s, e, sizeof e); snprintf(url, sizeof url, "https://v3.sg.media-imdb.com/suggestion/%c/%s.json", first, e);
  size_t len = 0; int st = 0; unsigned char *b = net_fetch_sync(url, &len, &st, 10000); cJSON *j = b && st == 200 ? cJSON_Parse((const char *)b) : NULL; free(b);
  Sg g[10]; int n = 0; const cJSON *x;
  cJSON_ArrayForEach(x, js_arr(j, "d")) { if (n >= 10) break; const char *id = js_str(x, "id", ""), *qid = js_str(x, "qid", ""); if (!imdb_ok(id)) continue;
    int isTv = !strcmp(qid, "tvSeries") || !strcmp(qid, "tvMiniSeries"), isMovie = !strcmp(qid, "movie") || !strcmp(qid, "tvMovie") || !strcmp(qid, "tvSpecial") || !strcmp(qid, "video");
    if (tv ? !isTv : !isMovie) continue; memset(&g[n], 0, sizeof g[n]); cpy(g[n].tt, sizeof g[n].tt, id); cpy(g[n].name, sizeof g[n].name, js_str(x, "l", "")); g[n].tv = tv; n++; }
  pthread_t t[10]; int ok[10] = { 0 }; for (int i = 0; i < n; i++) ok[i] = !pthread_create(&t[i], NULL, sg_worker, &g[i]); for (int i = 0; i < n; i++) if (ok[i]) pthread_join(t[i], NULL); else sg_worker(&g[i]);
  cJSON *res = cJSON_CreateArray(); for (int i = 0; i < n; i++) if (g[i].hit) { const char *k = tv ? "name" : "title"; if (!*js_str(g[i].hit, k, "")) { cJSON_DeleteItemFromObject(g[i].hit, k); cJSON_AddStringToObject(g[i].hit, k, g[i].name); } cJSON_AddItemToArray(res, g[i].hit); }
  add_page(metas, res, tv, 60); cJSON_Delete(res);
  /* the ones TMDB does not know by that id: as IMDb gives them */
  cJSON_ArrayForEach(x, js_arr(j, "d")) { const char *id = js_str(x, "id", ""); int known = 0, want = 0; for (int i = 0; i < n; i++) if (!strcmp(g[i].tt, id)) { want = 1; known = g[i].hit != NULL; } if (!want || known) continue;
    int dup = 0; const cJSON *m; cJSON_ArrayForEach(m, metas) if (!strcmp(js_str(m, "id", ""), id)) dup = 1; if (dup) continue;
    cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "id", id); cJSON_AddStringToObject(o, "type", tv ? "series" : "movie"); cJSON_AddStringToObject(o, "name", js_str(x, "l", ""));
    const char *img = js_str(js_obj(x, "i"), "imageUrl", ""); if (*img) cJSON_AddStringToObject(o, "poster", img); cJSON_AddStringToObject(o, "posterShape", "poster");
    int y = (int)js_num(x, "y", 0); if (y > 1800) { char ys[8]; snprintf(ys, sizeof ys, "%d", y); cJSON_AddStringToObject(o, "releaseInfo", ys); } cJSON_AddItemToArray(metas, o); }
  cJSON_Delete(j); }
static void search_loose(cJSON *metas, const char *q, int tv, const char *l) {
  search_imdb(metas, q, tv); /* (first: what people mean as they type) */
  int had = cJSON_GetArraySize(metas); search_add(metas, q, tv, l, 1, NULL, 0); /* then TMDB's own search */
  if (cJSON_GetArraySize(metas) - had >= 20) search_add(metas, q, tv, l, 2, NULL, 0);
  if (cJSON_GetArraySize(metas) >= 8) return;
  char w[300]; cpy(w, sizeof w, q); char *words[12]; int nw = 0; for (char *x = strtok(w, " "); x && nw < 12; x = strtok(NULL, " ")) words[nw++] = x;
  if (nw >= 2) { char head[300] = ""; size_t L = 0; for (int i = 0; i < nw - 1; i++) L += (size_t)snprintf(head + L, sizeof head - L, "%s%s", L ? " " : "", words[i]); search_add(metas, head, tv, l, 1, q, 1); } /* the last word unfinished */
  if (nw >= 1 && strlen(words[nw - 1]) >= 2 && cJSON_GetArraySize(metas) < 8 && nw == 1) { char pre[8]; snprintf(pre, sizeof pre, "%.3s", words[0]); if (strlen(pre) >= 3) search_add(metas, pre, tv, l, 1, q, 1); } /* one word being typed: its start */
  for (int skip = 0; nw >= 3 && skip < nw && cJSON_GetArraySize(metas) < 8; skip++) { char sub[300] = ""; size_t L = 0; for (int i = 0; i < nw; i++) if (i != skip) L += (size_t)snprintf(sub + L, sizeof sub - L, "%s%s", L ? " " : "", words[i]); search_add(metas, sub, tv, l, 1, NULL, 0); } }
static cJSON *catalog(const char *type, const char *cid, const char *extra) {
  int tv = !strcmp(type, "series"); if (!tv && strcmp(type, "movie")) return NULL;
  char l[16], l2[8], rg[8]; lang_of(l, sizeof l, l2, sizeof l2); pthread_mutex_lock(&M); cpy(rg, sizeof rg, region); pthread_mutex_unlock(&M);
  char g[64], q[200], sk[16], sim[24]; extra_get(extra, "genre", g, sizeof g); extra_get(extra, "search", q, sizeof q); extra_get(extra, "skip", sk, sizeof sk); extra_get(extra, "similar", sim, sizeof sim);
  int skip = atoi(sk), page = skip / 20 + 1, pages = 2; const char *T_ = tv ? "tv" : "movie"; char path[700];
  int gid = g[0] ? genre_id(tv, g) : 0; if (g[0] && !gid) { cJSON *o = cJSON_CreateObject(); cJSON_AddArrayToObject(o, "metas"); return o; }
  cJSON *o = cJSON_CreateObject(), *metas = cJSON_AddArrayToObject(o, "metas");
  if (!strcmp(cid, "tmdb.search")) { if (!q[0]) return o; search_loose(metas, q, tv, l); return o; }
  else if (!strcmp(cid, "tmdb.similar")) { if (!title_ok(sim)) return o; int id = tmdb_id_of(sim) ? tmdb_id_of(sim) : find_tmdb(sim, tv); if (!id) return o; snprintf(path, sizeof path, "/%s/%d/recommendations?language=%s&page=1", T_, id, l); pages = 1; page = 1;
    { cJSON *j = get(path); const cJSON *res = js_arr(j, "results"); if (!res || cJSON_GetArraySize(res) < 6) { cJSON_Delete(j); snprintf(path, sizeof path, "/%s/%d/similar?language=%s&page=1", T_, id, l); } else { add_page(metas, res, tv, 40); cJSON_Delete(j); return o; } } }
  else if (!strcmp(cid, "tmdb.trending")) snprintf(path, sizeof path, "/trending/%s/week?language=%s", T_, l);
  else if (!strcmp(cid, "tmdb.popular")) { if (gid) snprintf(path, sizeof path, "/discover/%s?language=%s&sort_by=popularity.desc&with_genres=%d", T_, l, gid); else snprintf(path, sizeof path, "/%s/popular?language=%s&region=%s", T_, l, rg); }
  else if (!strcmp(cid, "tmdb.top")) snprintf(path, sizeof path, "/discover/%s?language=%s&sort_by=vote_average.desc&vote_count.gte=%d%s%.0d", T_, l, tv ? 300 : 1000, gid ? "&with_genres=" : "", gid);
  else if (!strcmp(cid, "tmdb.new")) { if (tv) snprintf(path, sizeof path, "/tv/on_the_air?language=%s", l); else snprintf(path, sizeof path, "/movie/now_playing?language=%s&region=%s", l, rg); }
  else return o;
  for (int p = 0; p < pages; p++) { char full[760]; snprintf(full, sizeof full, "%s&page=%d", path, page + p); if (strstr(path, "&page=")) cpy(full, sizeof full, path);
    cJSON *j = get(full); add_page(metas, js_arr(j, "results"), tv, 40); int tp = (int)js_num(j, "total_pages", 1); cJSON_Delete(j); if (page + p >= tp) break; }
  return o; }

/* ---- a title's page ---- */
static void people(cJSON *m, const cJSON *credits) {
  const cJSON *cast = js_arr(credits, "cast"), *c; int n = 0; if (cast && cJSON_GetArraySize(cast)) { cJSON *a = cJSON_AddArrayToObject(m, "cast"); cJSON_ArrayForEach(c, cast) { if (n++ >= 12) break; cJSON_AddItemToArray(a, cJSON_CreateString(js_str(c, "name", ""))); } }
  const cJSON *crew = js_arr(credits, "crew"); cJSON *d = NULL; n = 0; if (crew) cJSON_ArrayForEach(c, crew) if (!strcmp(js_str(c, "job", ""), "Director") && n++ < 3) { if (!d) d = cJSON_AddArrayToObject(m, "director"); cJSON_AddItemToArray(d, cJSON_CreateString(js_str(c, "name", ""))); } }
static void trailers(cJSON *m, const cJSON *videos) {
  const cJSON *v; cJSON *a = NULL; int n = 0;
  for (int pass = 0; pass < 2; pass++) cJSON_ArrayForEach(v, js_arr(videos, "results")) { if (n >= 3 || strcmp(js_str(v, "site", ""), "YouTube")) continue; const char *ty = js_str(v, "type", "");
    if (pass == 0 ? strcmp(ty, "Trailer") : !strcmp(ty, "Trailer") || strcmp(ty, "Teaser")) continue; const char *k = js_str(v, "key", ""); if (!*k) continue;
    if (!a) a = cJSON_AddArrayToObject(m, "trailers"); cJSON *t = cJSON_CreateObject(); cJSON_AddStringToObject(t, "source", k); cJSON_AddStringToObject(t, "type", "Trailer"); cJSON_AddItemToArray(a, t); n++; } }
static void logo(cJSON *m, const cJSON *images, const char *l2) {
  const cJSON *a = js_arr(images, "logos"), *x; const char *best = NULL; int bs = -1;
  if (a) cJSON_ArrayForEach(x, a) { const char *il = js_str(x, "iso_639_1", ""), *fp = js_str(x, "file_path", ""); if (!*fp || strstr(fp, ".svg")) continue; int s = !strcmp(il, l2) ? 3 : !strcmp(il, "en") ? 2 : !*il ? 1 : 0; if (s > bs) { bs = s; best = fp; } }
  if (best && bs > 0) { char u[300]; snprintf(u, sizeof u, IMG "w500%s", best); cJSON_AddStringToObject(m, "logo", u); } }
static void iso(const char *d, char *out, size_t cap) { int y = 0, mo = 1, dd = 1; out[0] = 0; if (d && sscanf(d, "%d-%d-%d", &y, &mo, &dd) >= 1 && y > 1800) snprintf(out, cap, "%04d-%02d-%02dT00:00:00.000Z", y, mo, dd); }
/* the last pages asked, kept a while (a page is asked again as it opens, by the trailer, by Similar) */
typedef struct { char key[40]; char *json; time_t at; } MC; static MC MCache[48]; static int mcNext;
static char *mc_get(const char *k) { char *r = NULL; time_t now = time(NULL); pthread_mutex_lock(&M); for (int i = 0; i < 48; i++) if (MCache[i].json && !strcmp(MCache[i].key, k) && now - MCache[i].at < 6 * 3600) { r = strdup(MCache[i].json); break; } pthread_mutex_unlock(&M); return r; }
static void mc_put(const char *k, const char *s) { pthread_mutex_lock(&M); MC *c = &MCache[mcNext++ % 48]; free(c->json); cpy(c->key, sizeof c->key, k); c->json = strdup(s); c->at = time(NULL); pthread_mutex_unlock(&M); }
static cJSON *meta(const char *type, const char *id) {
  int tv = !strcmp(type, "series"); if (!title_ok(id)) return NULL;
  char l[16], l2[8]; lang_of(l, sizeof l, l2, sizeof l2);
  int tid = tmdb_id_of(id) ? tmdb_id_of(id) : find_tmdb(id, tv); if (!tid) return NULL;
  char p[400]; snprintf(p, sizeof p, "/%s/%d?language=%s&append_to_response=credits,videos,images,external_ids&include_image_language=%s,en,null&include_video_language=%s,en", tv ? "tv" : "movie", tid, l, l2, l2);
  cJSON *d = get(p); if (!d) return NULL;
  cJSON *o = cJSON_CreateObject(), *m = cJSON_AddObjectToObject(o, "meta");
  cJSON_AddStringToObject(m, "id", id); cJSON_AddStringToObject(m, "type", tv ? "series" : "movie"); cJSON_AddStringToObject(m, "name", js_str(d, tv ? "name" : "title", ""));
  { const char *pp = js_str(d, "poster_path", ""); if (*pp) { char u[300]; snprintf(u, sizeof u, IMG "w500%s", pp); cJSON_AddStringToObject(m, "poster", u); } }
  { const char *bp = js_str(d, "backdrop_path", ""); if (*bp) { char u[300]; snprintf(u, sizeof u, IMG "original%s", bp); cJSON_AddStringToObject(m, "background", u); } }
  logo(m, js_obj(d, "images"), l2);
  { const char *ov = js_str(d, "overview", ""); if (*ov) cJSON_AddStringToObject(m, "description", ov); }
  const char *rd = js_str(d, tv ? "first_air_date" : "release_date", "");
  { char y[8]; year_of(rd, y, sizeof y); if (y[0]) { if (tv) { char e[8]; year_of(js_str(d, "last_air_date", ""), e, sizeof e); const char *st = js_str(d, "status", ""); char ri[24];
        if (!strcmp(st, "Returning Series") || !strcmp(st, "In Production")) snprintf(ri, sizeof ri, "%s\xe2\x80\x93", y); else if (e[0] && strcmp(e, y)) snprintf(ri, sizeof ri, "%s\xe2\x80\x93%s", y, e); else cpy(ri, sizeof ri, y);
        cJSON_AddStringToObject(m, "releaseInfo", ri); } else cJSON_AddStringToObject(m, "releaseInfo", y); }
    char is[40]; iso(rd, is, sizeof is); if (is[0]) cJSON_AddStringToObject(m, "released", is); }
  { double va = js_num(d, "vote_average", 0); if (va > 0) { char r[8]; snprintf(r, sizeof r, "%.1f", va); cJSON_AddStringToObject(m, "imdbRating", r); } }
  { const cJSON *g = js_arr(d, "genres"), *x; if (g && cJSON_GetArraySize(g)) { cJSON *a = cJSON_AddArrayToObject(m, "genres"); cJSON_ArrayForEach(x, g) cJSON_AddItemToArray(a, cJSON_CreateString(js_str(x, "name", ""))); } }
  { int rt = (int)js_num(d, "runtime", 0); if (!rt) { const cJSON *er = js_arr(d, "episode_run_time"); if (er && cJSON_GetArraySize(er)) rt = (int)cJSON_GetArrayItem(er, 0)->valuedouble; } if (rt > 0) { char s[16]; snprintf(s, sizeof s, "%d min", rt); cJSON_AddStringToObject(m, "runtime", s); } }
  { const cJSON *c = js_arr(d, tv ? "origin_country" : "production_countries"); if (c && cJSON_GetArraySize(c)) { const cJSON *f = cJSON_GetArrayItem(c, 0); const char *cc = cJSON_IsString(f) ? f->valuestring : js_str(f, "iso_3166_1", ""); if (*cc) cJSON_AddStringToObject(m, "country", cc); } }
  people(m, js_obj(d, "credits")); if (tv) { const cJSON *cb = js_arr(d, "created_by"), *x; if (cb && cJSON_GetArraySize(cb) && !js_arr(m, "director")) { cJSON *a = cJSON_AddArrayToObject(m, "director"); cJSON_ArrayForEach(x, cb) cJSON_AddItemToArray(a, cJSON_CreateString(js_str(x, "name", ""))); } }
  trailers(m, js_obj(d, "videos"));
  { cJSON *bh = cJSON_AddObjectToObject(m, "behaviorHints"); if (!tv) cJSON_AddStringToObject(bh, "defaultVideoId", id); }
  cJSON_AddNumberToObject(m, "moviedb_id", tid);
  if (tv) { /* the seasons, 20 at a time (TMDB's limit for one call) */
    cJSON *vids = cJSON_AddArrayToObject(m, "videos"); const cJSON *ss = js_arr(d, "seasons"), *s; int nums[200], ns = 0;
    if (ss) cJSON_ArrayForEach(s, ss) if (ns < 200) nums[ns++] = (int)js_num(s, "season_number", -1);
    for (int b = 0; b < ns; b += 20) { char ap[400] = ""; size_t L = 0; for (int i = b; i < ns && i < b + 20; i++) if (nums[i] >= 0) L += (size_t)snprintf(ap + L, sizeof ap - L, "%sseason/%d", L ? "," : "", nums[i]);
      if (!ap[0]) continue; char q[600]; snprintf(q, sizeof q, "/tv/%d?language=%s&append_to_response=%s", tid, l, ap); cJSON *sj = get(q); if (!sj) continue;
      for (int i = b; i < ns && i < b + 20; i++) { char k[24]; snprintf(k, sizeof k, "season/%d", nums[i]); const cJSON *se = js_obj(sj, k), *e;
        cJSON_ArrayForEach(e, js_arr(se, "episodes")) { int sn = (int)js_num(e, "season_number", nums[i]), en = (int)js_num(e, "episode_number", 0); if (en <= 0) continue;
          cJSON *v = cJSON_CreateObject(); char vid[48]; snprintf(vid, sizeof vid, "%s:%d:%d", id, sn, en); cJSON_AddStringToObject(v, "id", vid);
          const char *nm = js_str(e, "name", ""); char tt[200]; if (*nm) cpy(tt, sizeof tt, nm); else snprintf(tt, sizeof tt, "%s %d", T("Episode"), en);
          cJSON_AddStringToObject(v, "name", tt); cJSON_AddStringToObject(v, "title", tt); cJSON_AddNumberToObject(v, "season", sn); cJSON_AddNumberToObject(v, "episode", en); cJSON_AddNumberToObject(v, "number", en);
          char is[40]; iso(js_str(e, "air_date", ""), is, sizeof is); if (is[0]) cJSON_AddStringToObject(v, "released", is); else cJSON_AddStringToObject(v, "released", "2100-01-01T00:00:00.000Z"); /* (no date yet: not out) */
          const char *ov = js_str(e, "overview", ""); if (*ov) { cJSON_AddStringToObject(v, "overview", ov); cJSON_AddStringToObject(v, "description", ov); }
          const char *sp = js_str(e, "still_path", ""); if (*sp) { char u[300]; snprintf(u, sizeof u, IMG "w500%s", sp); cJSON_AddStringToObject(v, "thumbnail", u); }
          cJSON_AddItemToArray(vids, v); } }
      cJSON_Delete(sj); } }
  cJSON_Delete(d); return o; }

/* ---- the server's side: "/cat" + /manifest.json, /catalog/..., /meta/... ---- */
char *tmdbcat_http(const char *path) {
  char p[2048]; cpy(p, sizeof p, path); size_t L = strlen(p); if (L > 5 && !strcmp(p + L - 5, ".json")) p[L - 5] = 0; else return NULL;
  char *seg[5] = { 0 }; int ns = 0; for (char *t = strtok(p, "/"); t && ns < 5; t = strtok(NULL, "/")) seg[ns++] = t;
  cJSON *r = NULL; char key[48] = "";
  if (ns == 1 && !strcmp(seg[0], "manifest")) r = manifest();
  else if (ns >= 3 && !strcmp(seg[0], "catalog")) { urldec(seg[2]); r = catalog(seg[1], seg[2], ns >= 4 ? seg[3] : ""); }
  else if (ns == 3 && !strcmp(seg[0], "meta")) { urldec(seg[2]); char l[16], l2[8]; lang_of(l, sizeof l, l2, sizeof l2); snprintf(key, sizeof key, "%s|%s|%s", seg[1], seg[2], l);
    char *hit = mc_get(key); if (hit) return hit; r = meta(seg[1], seg[2]); }
  if (!r) return NULL; char *s = cJSON_PrintUnformatted(r); cJSON_Delete(r); if (s && key[0]) mc_put(key, s); return s; }

/* ---- what the IPTV matching needs: a title's TMDB id, year and its names ---- */
int tmdbcat_titles(const char *type, const char *imdb, TmdbTitles *out) {
  memset(out, 0, sizeof *out); int tv = !strcmp(type, "series"); if (!title_ok(imdb)) return 0;
  static struct { char key[24]; TmdbTitles t; time_t at; } C[64]; static int cn; char k[24]; snprintf(k, sizeof k, "%c%s", tv ? 's' : 'm', imdb);
  pthread_mutex_lock(&M); for (int i = 0; i < 64; i++) if (!strcmp(C[i].key, k) && time(NULL) - C[i].at < 86400) { *out = C[i].t; pthread_mutex_unlock(&M); return 1; } pthread_mutex_unlock(&M);
  int id = tmdb_id_of(imdb) ? tmdb_id_of(imdb) : find_tmdb(imdb, tv); if (!id) return 0; out->tmdb = id;
  char l[16], l2[8]; lang_of(l, sizeof l, l2, sizeof l2); char p[200];
  snprintf(p, sizeof p, "/%s/%d?language=%s&append_to_response=translations", tv ? "tv" : "movie", id, l); cJSON *d = get(p); if (!d) return 0;
  cpy(out->name[0], sizeof out->name[0], js_str(d, tv ? "name" : "title", "")); cpy(out->name[1], sizeof out->name[1], js_str(d, tv ? "original_name" : "original_title", ""));
  int n = 2; const cJSON *tr = js_arr(js_obj(d, "translations"), "translations"), *x;
  if (tr) cJSON_ArrayForEach(x, tr) { if (n >= 6) break; const char *il = js_str(x, "iso_639_1", ""); if (strcmp(il, "en") && strcmp(il, "es")) continue; const char *t = js_str(js_obj(x, "data"), tv ? "name" : "title", ""); if (*t) cpy(out->name[n++], sizeof out->name[0], t); }
  out->nnames = n; out->year = atoi(js_str(d, tv ? "first_air_date" : "release_date", "")); cJSON_Delete(d);
  pthread_mutex_lock(&M); int s = cn++ % 64; cpy(C[s].key, sizeof C[s].key, k); C[s].t = *out; C[s].at = time(NULL); pthread_mutex_unlock(&M); return 1; }

/* ---- main thread ---- */
int tmdbcat_url(const char *suffix, char *out, size_t cap) { char s[1200]; snprintf(s, sizeof s, "/cat%s", suffix ? suffix : ""); return httpd_url_local(s, out, cap); }
void tmdbcat_tick(void) {
  static double at; static unsigned seenG; static char seenL[16]; static int putG = -1; double now = app_now();
  if (now - at < 3 && putG == gReady) return; at = now;
  if (!tmdb_has_key()) { sb_addons_put_local("mx.lumatv.tmdb", NULL, 1); return; }
  { const char *ui = i18n_lang(); char l[16], r[8] = "US";
    if (!strcmp(ui, "es")) { cpy(l, sizeof l, "es-MX"); cpy(r, sizeof r, "MX"); } else if (!strcmp(ui, "pt-BR")) { cpy(l, sizeof l, "pt-BR"); cpy(r, sizeof r, "BR"); } else if (!strcmp(ui, "pt")) { cpy(l, sizeof l, "pt-PT"); cpy(r, sizeof r, "PT"); }
    else if (!strcmp(ui, "en")) cpy(l, sizeof l, "en-US"); else { cpy(l, sizeof l, ui); size_t n = strlen(ui); if (n == 2) { r[0] = (char)toupper((unsigned char)ui[0]); r[1] = (char)toupper((unsigned char)ui[1]); r[2] = 0; } }
    pthread_mutex_lock(&M); cpy(lang, sizeof lang, l); cpy(lang2, sizeof lang2, ui); lang2[2] = 0; cpy(region, sizeof region, r); int need = strcmp(gLang, l) && !gBusy; if (need) gBusy = 1; pthread_mutex_unlock(&M);
    if (need || strcmp(seenL, l) || tmdb_generation() != seenG) { cpy(seenL, sizeof seenL, l); seenG = tmdb_generation();
      if (need) { pthread_t t; if (pthread_create(&t, NULL, genre_worker, NULL)) { pthread_mutex_lock(&M); gBusy = 0; pthread_mutex_unlock(&M); } else pthread_detach(t); } } }
  /* the entry: first in the list (its catalogs first on Home and Discover; its pages asked first) */
  char u[400]; if (!tmdbcat_url("/manifest.json", u, sizeof u)) return;
  cJSON *e = cJSON_CreateObject(); cJSON_AddStringToObject(e, "transportUrl", u); cJSON_AddStringToObject(e, "transportName", "http");
  cJSON_AddItemToObject(e, "manifest", manifest());
  cJSON *f = cJSON_AddObjectToObject(e, "flags"); cJSON_AddBoolToObject(f, "official", 0); cJSON_AddBoolToObject(f, "protected", 1); cJSON_AddBoolToObject(f, "lumaLocal", 1);
  sb_addons_put_local("mx.lumatv.tmdb", e, 1); cJSON_Delete(e); putG = gReady; }
