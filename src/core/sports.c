/* Luma: Sports. Today's games of the leagues followed (ESPN's public scoreboards: no key), each one shown as a channel
   of Live TV ("sport:<league>:<event>"). Starting one finds where it is on: the channels that carry it (the TV
   channels ESPN names for it, in every IPTV list and in the addons' live catalogs) and the channels named after it
   (the two teams, the event), each one's streams offered as a channel's are, the first that plays playing.
   The schedule is fetched on a thread of its own every few minutes while Sports is open (every half hour otherwise)
   and taken in on the main thread. */
#include "core/sports.h"
#include "core/iptv.h"
#include "core/live.h"
#include "core/net.h"
#include "core/json.h"
#include "core/i18n.h"
#include "core/app.h"
#include "core/stremio.h"
#include "core/addons.h"
#include "cJSON.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

typedef struct { const char *sport, *league, *name, *logo; } League;
static const League LG[] = {
  { "soccer", "mex.1", "Liga MX", "https://a.espncdn.com/i/leaguelogos/soccer/500/22.png" },
  { "soccer", "uefa.champions", "Champions League", "https://a.espncdn.com/i/leaguelogos/soccer/500/2.png" },
  { "soccer", "eng.1", "Premier League", "https://a.espncdn.com/i/leaguelogos/soccer/500/23.png" },
  { "soccer", "esp.1", "LaLiga", "https://a.espncdn.com/i/leaguelogos/soccer/500/15.png" },
  { "soccer", "usa.1", "MLS", "https://a.espncdn.com/i/leaguelogos/soccer/500/19.png" },
  { "football", "nfl", "NFL", "https://a.espncdn.com/i/teamlogos/leagues/500/nfl.png" },
  { "basketball", "nba", "NBA", "https://a.espncdn.com/i/teamlogos/leagues/500/nba.png" },
  { "baseball", "mlb", "MLB", "https://a.espncdn.com/i/teamlogos/leagues/500/mlb.png" },
  { "hockey", "nhl", "NHL", "https://a.espncdn.com/i/teamlogos/leagues/500/nhl.png" },
  { "mma", "ufc", "UFC", "https://a.espncdn.com/i/teamlogos/leagues/500/ufc.png" },
  { "racing", "f1", "F\xc3\xb3rmula 1", "https://a.espncdn.com/i/teamlogos/leagues/500/f1.png" },
};
#define NLG ((int)(sizeof LG / sizeof *LG))
#define MAXEV 300
typedef struct { char id[24], title[96], detail[48], logo[300], hlogo[300], alogo[300], sa[8], sh[8]; char home[3][48], away[3][48], bc[8][40]; int lg, state, nbc, day, teams; long long start; double chg; } Ev; /* day: 0 today, 1 tomorrow; chg: when its score last changed (the cards' pulse) */ /* state: 0 to come, 1 on now, 2 over */
static Ev E[MAXEV], EN[MAXEV]; static int nE, nEN, ready, busy; static unsigned gen = 1, listGen = 1, listSig; static double lastAt = -1e9, seenAt = -1e9; static int open_; static pthread_mutex_t M = PTHREAD_MUTEX_INITIALIZER;
static void ev_name(const Ev *e, char *out, size_t cap);
static void cpy(char *d, size_t cap, const char *s);
/* Luma: the sports addons' events (an addon with catalogs of its own kind, "sport", "events": Sports Streams and the like),
   asked with the schedule, so a game's sources take their event's streams too */
#define MAXAC 12
#define MAXAE 400
typedef struct { char url[SB_ADDON_REQ + 256], type[16]; } AdCat; typedef struct { char id[160], type[16], name[160]; } AdEv;
static AdCat AC[MAXAC]; static int nAC; static AdEv AE[MAXAE], AEN[MAXAE]; static int nAE, nAEN;
static int odd_type(const char *t) { return t && *t && strcmp(t, "movie") && strcmp(t, "series") && strcmp(t, "anime") && strcmp(t, "other") && strcmp(t, "tv") && strcmp(t, "channel"); }
static void ad_cats(void) { nAC = 0; cJSON *a = sb_addons(); const cJSON *ad; if (!a) return; /* (main thread: the addon list is its) */
  cJSON_ArrayForEach(ad, a) { if (!sb_addon_on(ad)) continue; const cJSON *cats = js_arr(js_obj(ad, "manifest"), "catalogs"), *cat; char base[SB_ADDON_BASE], aq[SB_ADDON_Q]; int got = 0;
    cJSON_ArrayForEach(cat, cats) { const char *t = js_str(cat, "type", ""), *id = js_str(cat, "id", ""); if (!odd_type(t) || !*id || nAC >= MAXAC || got >= 4) continue;
      const cJSON *rq = js_arr(cat, "extraRequired"); if (rq && cJSON_GetArraySize(rq) > 0) continue; { int req = 0; const cJSON *x; cJSON_ArrayForEach(x, js_arr(cat, "extra")) if (cJSON_IsTrue(cJSON_GetObjectItem(x, "isRequired"))) req = 1; if (req) continue; }
      if (!got) { addon_base(ad, base, sizeof base); addon_query(ad, aq, sizeof aq); } AdCat *c = &AC[nAC++]; got++; addon_url(c->url, sizeof c->url, base, "catalog", t, id, NULL); addon_q_add(c->url, sizeof c->url, aq); cpy(c->type, sizeof c->type, t); } } }
static void cpy(char *d, size_t cap, const char *s) { snprintf(d, cap, "%s", s ? s : ""); }
static long long iso_time(const char *s) { int y, mo, d, h = 0, mi = 0; if (!s || sscanf(s, "%d-%d-%dT%d:%d", &y, &mo, &d, &h, &mi) < 3) return 0; struct tm t; memset(&t, 0, sizeof t); t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d; t.tm_hour = h; t.tm_min = mi; return (long long)timegm(&t); }

/* ---- the schedule (a thread) ---- */
static void team_names(const cJSON *c, char out[3][48]) { const cJSON *t = js_obj(c, "team"); if (!t) t = js_obj(c, "athlete");
  cpy(out[0], 48, js_str(t, "shortDisplayName", "")); cpy(out[1], 48, js_str(t, "displayName", "")); cpy(out[2], 48, js_str(t, "name", js_str(t, "fullName", ""))); }
static void parse_league(int li, const cJSON *j, Ev *out, int *n) {
  const cJSON *ev; long long now = (long long)time(NULL);
  cJSON_ArrayForEach(ev, js_arr(j, "events")) { if (*n >= MAXEV) return;
    Ev *e = &out[*n]; memset(e, 0, sizeof *e); e->lg = li; cpy(e->id, sizeof e->id, js_str(ev, "id", "")); if (!e->id[0]) continue;
    e->start = iso_time(js_str(ev, "date", ""));
    const cJSON *st = js_obj(js_obj(ev, "status"), "type"); const char *s = js_str(st, "state", "pre"); e->state = !strcmp(s, "in") ? 1 : !strcmp(s, "post") ? 2 : 0; cpy(e->detail, sizeof e->detail, js_str(st, "shortDetail", ""));
    if (e->state == 2 && now - e->start > 8 * 3600) continue; /* (over long ago: not today's) */
    const cJSON *comp = cJSON_GetArrayItem(js_arr(ev, "competitions"), 0), *c;
    cJSON_ArrayForEach(c, js_arr(comp, "competitors")) { const char *ha = js_str(c, "homeAway", ""); int home = !strcmp(ha, "home") || (!*ha && !e->home[0][0]);
      const char *lo = js_str(js_obj(c, "team"), "logo", ""); if (!*lo) lo = js_str(js_obj(js_obj(c, "athlete"), "flag"), "href", "");
      if (home && !e->home[0][0]) { team_names(c, e->home); cpy(e->sh, sizeof e->sh, js_str(c, "score", "")); cpy(e->hlogo, sizeof e->hlogo, lo); if (*lo) cpy(e->logo, sizeof e->logo, lo); }
      else if (!e->away[0][0]) { team_names(c, e->away); cpy(e->sa, sizeof e->sa, js_str(c, "score", "")); cpy(e->alogo, sizeof e->alogo, lo); if (!e->logo[0] && *lo) cpy(e->logo, sizeof e->logo, lo); } }
    if (!e->logo[0]) cpy(e->logo, sizeof e->logo, LG[li].logo);
    const char *sport = LG[li].sport; int teams = e->home[0][0] && e->away[0][0] && strcmp(sport, "mma") && strcmp(sport, "racing");
    e->teams = teams; if (teams) snprintf(e->title, sizeof e->title, "%s vs %s", e->away[0], e->home[0]); else cpy(e->title, sizeof e->title, js_str(ev, "shortName", js_str(ev, "name", "")));
    if (!teams) { e->home[0][0] = e->away[0][0] = 0; cpy(e->home[1], 48, js_str(ev, "name", "")); } /* (a fight night, a race: matched by its own name) */
    const cJSON *b, *nm; cJSON_ArrayForEach(b, js_arr(comp, "broadcasts")) cJSON_ArrayForEach(nm, js_arr(b, "names")) if (cJSON_IsString(nm) && e->nbc < 8) cpy(e->bc[e->nbc++], 40, nm->valuestring);
    cJSON_ArrayForEach(b, js_arr(comp, "geoBroadcasts")) { const char *sn = js_str(js_obj(b, "media"), "shortName", ""); int dup = 0; for (int k = 0; k < e->nbc; k++) if (!strcasecmp(e->bc[k], sn)) dup = 1; if (*sn && !dup && e->nbc < 8) cpy(e->bc[e->nbc++], 40, sn); }
    (*n)++; } }
static int ev_cmp(const void *a, const void *b) { const Ev *x = a, *y = b; int ox = x->state == 1 ? 0 : x->state == 0 ? 1 : 2, oy = y->state == 1 ? 0 : y->state == 0 ? 1 : 2; if (ox != oy) return ox - oy; return x->start < y->start ? -1 : x->start > y->start; }
static void *worker(void *a) { (void)a;
  static Ev tmp[MAXEV]; int n = 0; time_t now = time(NULL), t0 = now - 86400, t1 = now + 86400; struct tm l0, l1; localtime_r(&t0, &l0); localtime_r(&t1, &l1);
  char d0[12], d1[12]; strftime(d0, sizeof d0, "%Y%m%d", &l0); strftime(d1, sizeof d1, "%Y%m%d", &l1);
  char dm[12]; { struct tm lm; localtime_r(&now, &lm); strftime(dm, sizeof dm, "%Y%m%d", &lm); }
  for (int i = 0; i < NLG; i++) { int before = n, st = 0;
    /* day by day (ESPN refuses a range for most leagues): in Spanish, and a day refused so, plainly */
    for (int a = 0; a < 6; a++) { const char *dd = a / 2 == 0 ? d0 : a / 2 == 1 ? dm : d1; char url[400];
      if ((a & 1) && st == 200) continue; /* (that day came in Spanish) */
      snprintf(url, sizeof url, "https://site.api.espn.com/apis/site/v2/sports/%s/%s/scoreboard?dates=%s%s", LG[i].sport, LG[i].league, dd, (a & 1) ? "" : "&lang=es&region=mx&limit=200");
      size_t len = 0; int s1 = 0; unsigned char *b = net_fetch_sync(url, &len, &s1, 15000); cJSON *j = b && s1 == 200 ? cJSON_Parse((const char *)b) : NULL;
      if (s1 != 200) fprintf(stderr, "[sports] %s %s: HTTP %d%s\n", LG[i].name, dd, s1, (a & 1) ? "" : " (in Spanish)");
      free(b); st = s1;
      if (j) { int m0 = n; parse_league(i, j, tmp, &n); for (int k = m0; k < n; k++) for (int q = before; q < m0; q++) if (!strcmp(tmp[q].id, tmp[k].id)) { tmp[k--] = tmp[--n]; break; } } /* (a game on two days, once) */
      cJSON_Delete(j); }
    /* today's only (local): those of yesterday still on, those of tomorrow out */
    struct tm lt; localtime_r(&now, &lt); lt.tm_hour = lt.tm_min = lt.tm_sec = 0; lt.tm_isdst = -1; long long dayFrom = (long long)mktime(&lt), dayTo = dayFrom + 86400 + 4 * 3600;
    int w = before; for (int k = before; k < n; k++) if ((tmp[k].start >= dayFrom - 3600 && tmp[k].start < dayFrom + 2 * 86400) || tmp[k].state == 1) { tmp[k].day = tmp[k].state != 1 && tmp[k].start >= dayTo ? 1 : 0; tmp[w++] = tmp[k]; } n = w; (void)dayTo; /* (today's, and tomorrow's for the scores' Tomorrow) */
    (void)st; }
  qsort(tmp, (size_t)n, sizeof(Ev), ev_cmp);
  static AdEv ae[MAXAE]; int nae = 0; static time_t aeAt; int aeDo = now - aeAt >= 300 || !aeAt; if (aeDo) aeAt = now; /* (the addons' events: every 5 minutes at most) */
  for (int c = 0; aeDo && c < nAC; c++) { size_t len = 0; int s1 = 0; unsigned char *b = net_fetch_sync(AC[c].url, &len, &s1, 15000); cJSON *j = b && s1 == 200 ? cJSON_Parse((const char *)b) : NULL; free(b); int before = nae; const cJSON *m;
    cJSON_ArrayForEach(m, js_arr(j, "metas")) { if (nae >= MAXAE) break; const char *id = js_str(m, "id", ""), *nm = js_str(m, "name", ""); if (!*id || !*nm) continue; AdEv *x = &ae[nae++]; cpy(x->id, sizeof x->id, id); cpy(x->name, sizeof x->name, nm); cpy(x->type, sizeof x->type, js_str(m, "type", AC[c].type)); }
    cJSON_Delete(j); fprintf(stderr, "[sports] addon events: %d from a %s catalog%s\n", nae - before, AC[c].type, s1 == 200 ? "" : " (no answer)"); }
  pthread_mutex_lock(&M); memcpy(EN, tmp, sizeof(Ev) * (size_t)n); nEN = n; if (aeDo) { memcpy(AEN, ae, sizeof(AdEv) * (size_t)nae); nAEN = nae; } ready = 1; busy = 0; pthread_mutex_unlock(&M);
  fprintf(stderr, "[sports] today: %d games\n", n); return NULL; }
void sports_open(int on) { open_ = on; if (on) { double now = app_now(); if (now - lastAt > 120) lastAt = -1e9; } }
int sports_is_open(void) { return open_; }
void sports_tick(void) {
  pthread_mutex_lock(&M); if (ready) { double t = app_now(); for (int i = 0; i < nEN; i++) { EN[i].chg = 0; for (int k = 0; k < nE; k++) if (!strcmp(E[k].id, EN[i].id) && E[k].lg == EN[i].lg) { EN[i].chg = strcmp(E[k].sa, EN[i].sa) || strcmp(E[k].sh, EN[i].sh) ? t : E[k].chg; break; } }
      unsigned ls = 2166136261u; for (int i = 0; i < nEN; i++) for (const char *q = EN[i].id; *q; q++) ls = (ls ^ (unsigned char)*q) * 16777619u; if (ls != listSig) { listSig = ls; listGen++; }
      memcpy(E, EN, sizeof(Ev) * (size_t)nEN); nE = nEN; memcpy(AE, AEN, sizeof(AdEv) * (size_t)nAEN); nAE = nAEN; ready = 0; gen++; } int b = busy; pthread_mutex_unlock(&M);
  double now = app_now(), every = now - seenAt < 3 ? 30 : open_ ? 120 : 1800; /* (the scores on screen: every 30 s) */ if (b || now - lastAt < every || !app_splash_done) return; lastAt = now;
  ad_cats(); pthread_mutex_lock(&M); busy = 1; pthread_mutex_unlock(&M); pthread_t t; if (pthread_create(&t, NULL, worker, NULL)) { pthread_mutex_lock(&M); busy = 0; pthread_mutex_unlock(&M); } else pthread_detach(t); }
unsigned sports_gen(void) { return gen; }
unsigned sports_list_gen(void) { return listGen; }
void sports_scores_seen(void) { seenAt = app_now(); if (lastAt > seenAt - 1e8 && seenAt - lastAt > 30) lastAt = -1e9; } /* (shown again after a while: asked at once) */
/* ---- the score cards ---- */
static void card_of(const Ev *e, ScoreCard *c) { memset(c, 0, sizeof *c); snprintf(c->id, sizeof c->id, "sport:%d:%s", e->lg, e->id); cpy(c->title, sizeof c->title, e->title);
  cpy(c->home, sizeof c->home, e->home[0]); cpy(c->away, sizeof c->away, e->away[0]); cpy(c->homeLogo, sizeof c->homeLogo, e->hlogo); cpy(c->awayLogo, sizeof c->awayLogo, e->alogo); cpy(c->sh, sizeof c->sh, e->sh); cpy(c->sa, sizeof c->sa, e->sa);
  cpy(c->detail, sizeof c->detail, e->detail); if (e->nbc) cpy(c->tv, sizeof c->tv, e->bc[0]); c->league = LG[e->lg].name; c->leagueLogo = LG[e->lg].logo; c->state = e->state; c->day = e->day; c->teams = e->teams; c->start = e->start; c->changedAt = e->chg;
  if (e->start) { time_t t = (time_t)e->start; struct tm lt; localtime_r(&t, &lt); strftime(c->when, sizeof c->when, "%H:%M", &lt); } }
int sports_cards(int filter, ScoreCard *out, int max) { int n = 0;
  for (int i = 0; i < nE && n < max; i++) { const Ev *e = &E[i]; int ok = filter == 0 ? 1 : filter == 1 ? e->state == 1 : filter == 2 ? e->day == 0 : filter == 3 ? e->day == 1 : filter >= 10 ? e->lg == filter - 10 : 0; if (ok) card_of(e, &out[n++]); }
  return n; }
int sports_today_count(void) { int n = 0; for (int i = 0; i < nE; i++) n += E[i].day == 0; return n; }
int sports_card(const char *id, ScoreCard *out) { if (!sports_is(id)) return 0; int li = atoi(id + 6); const char *eid = strchr(id + 6, ':'); if (!eid) return 0; for (int i = 0; i < nE; i++) if (E[i].lg == li && !strcmp(E[i].id, eid + 1)) { card_of(&E[i], out); return 1; } return 0; }
int sports_items(ItemList *out, int max) { /* Home's Scores row: those on now, then today's to come, then today's over; "See all" last */
  memset(out, 0, sizeof *out); out->items = calloc((size_t)max + 1, sizeof(Item)); if (!out->items) return 0;
  for (int i = 0; i < nE && out->n < max; i++) { if (E[i].day != 0) continue; Item *it = &out->items[out->n++]; snprintf(it->id, sizeof it->id, "sport:%d:%s", E[i].lg, E[i].id); cpy(it->type, sizeof it->type, "tv"); ev_name(&E[i], it->name, sizeof it->name); cpy(it->logo, sizeof it->logo, E[i].logo); cpy(it->poster, sizeof it->poster, E[i].logo); }
  if (out->n) { Item *m = &out->items[out->n++]; cpy(m->id, sizeof m->id, SCORES_ALL_ID); cpy(m->type, sizeof m->type, "scores"); cpy(m->name, sizeof m->name, T("See all")); }
  out->total = out->n; return out->n; }

/* ---- the games as channels ---- */
static void ev_name(const Ev *e, char *out, size_t cap);
static void ev_name(const Ev *e, char *out, size_t cap) {
  char hm[16] = ""; if (e->start) { time_t t = (time_t)e->start; struct tm lt; localtime_r(&t, &lt); strftime(hm, sizeof hm, "%H:%M", &lt); }
  if (e->state == 1) { if (e->sa[0] || e->sh[0]) snprintf(out, cap, "%s \xc2\xb7 %s-%s \xc2\xb7 %s", e->title, e->sa, e->sh, T("Live")); else snprintf(out, cap, "%s \xc2\xb7 %s", e->title, T("Live")); }
  else if (e->state == 2) { if (e->sa[0] || e->sh[0]) snprintf(out, cap, "%s \xc2\xb7 %s-%s \xc2\xb7 %s", e->title, e->sa, e->sh, T("Final")); else snprintf(out, cap, "%s \xc2\xb7 %s", e->title, T("Final")); }
  else snprintf(out, cap, "%s \xc2\xb7 %s", e->title, hm); }
static void ev_ch(const Ev *e, LiveCh *c) { memset(c, 0, sizeof *c); snprintf(c->id, sizeof c->id, "sport:%d:%s", e->lg, e->id); cpy(c->type, sizeof c->type, "tv"); ev_name(e, c->name, sizeof c->name); cpy(c->logo, sizeof c->logo, e->logo); cpy(c->poster, sizeof c->poster, e->logo); }
int sports_leagues(void) { return NLG; }
const char *sports_league_name(int i) { return i >= 0 && i < NLG ? LG[i].name : ""; }
int sports_games(int league, LiveCh *out, int max) { int n = 0; for (int i = 0; i < nE && n < max; i++) if (E[i].day == 0 && (league < 0 || E[i].lg == league)) ev_ch(&E[i], &out[n++]); return n; }
int sports_is(const char *id) { return id && !strncmp(id, "sport:", 6); }

/* ---- names as they are compared: small letters without accents, letters and digits, no country or quality tags ---- */
static void fold(const char *in, char *out, size_t cap) {
  size_t o = 0; int depth = 0; const char *s = in; { const char *bar = strrchr(s, '|'); if (bar && bar - s <= 10) s = bar + 1; }
  for (const unsigned char *p = (const unsigned char *)s; *p && o + 2 < cap; p++) { unsigned c = *p;
    if (c == '(' || c == '[') { depth++; continue; } if (c == ')' || c == ']') { if (depth) depth--; out[o++] = ' '; continue; } if (depth) continue;
    if (c == 0xc3 && p[1]) { unsigned d = p[1]; p++; const char *m = "aaaaaaaceeeeiiiidnooooo ouuuuyty"; out[o++] = d >= 0xa0 && d <= 0xbf ? m[d - 0xa0] : d >= 0x80 && d <= 0x9f ? (char)tolower((unsigned char)m[d - 0x80]) : ' '; continue; }
    out[o++] = c < 0x80 && isalnum(c) ? (char)tolower(c) : ' '; }
  out[o] = 0;
  static const char *const TAGS[] = { "hd", "fhd", "uhd", "sd", "4k", "hevc", "h265", "1080p", "720p", "mx", "us", "usa", "latam", "lat", "es", "ar", "co", "cl", "pe", "br", "ca", "uk", "en", "sp", "spa", "mex", "live", "vip", NULL };
  char *w[40]; int nw = 0; char tmp[400]; cpy(tmp, sizeof tmp, out); for (char *t = strtok(tmp, " "); t && nw < 40; t = strtok(NULL, " ")) { int tag = 0; for (int i = 0; TAGS[i]; i++) if (!strcmp(t, TAGS[i])) tag = 1; if (!tag) w[nw++] = t; }
  o = 0; out[0] = 0; for (int i = 0; i < nw && o + 1 < cap; i++) o += (size_t)snprintf(out + o, cap - o, "%s%s", o ? " " : "", w[i]); }
static void compact(const char *in, char *out, size_t cap) { size_t o = 0; for (; *in && o + 1 < cap; in++) if (*in != ' ') out[o++] = *in; out[o] = 0; }
/* a sports channel by its name (the Sports channels tab) */
int sports_channel(const char *name) {
  static const char *const K[] = { "espn", "fox sports", "foxsports", "tudn", "dazn", "bein", "sky sports", "skysports", "tnt sports", "tntsports", "nba tv", "nbatv", "nfl", "mlb", "nhl", "ufc", "f1 tv", "claro sports", "clarosports",
    "afizzionados", "gol tv", "goltv", "golazo", "win sports", "directv sports", "dsports", "movistar deportes", "m deportes", "la liga", "laliga", "premier league", "eurosport", "fubo", "bally sports", "cbs sports", "nbc sports",
    "telemundo deportes", "deportes", "sports", "sport", "futbol", "football", "wwe", "aew", "boxing", "box ", "fight", "ppv", "tyc", "vix", "caliente", "azteca deportes", "tvc deportes", "star+ ", "max sports", NULL };
  char f[300]; fold(name, f, sizeof f); size_t L = strlen(f); char p[310]; snprintf(p, sizeof p, "%s ", f); (void)L;
  for (int i = 0; K[i]; i++) if (strstr(p, K[i])) return 1; return 0; }
/* an IPTV group of events (PPV, today's games) (the Events tab) */
int sports_event_group(const char *title) {
  static const char *const K[] = { "event", "evento", "ppv", "pay per view", "live events", "en vivo deportes", "partidos", "match", "jornada", "fight", "peleas", "boxeo", "boxing", "wwe", "aew", "ufc", "lucha", "nfl game", "nba game", "mlb game", "nhl game", "sports pass", "replay", NULL };
  char f[300]; fold(title, f, sizeof f); for (int i = 0; K[i]; i++) if (strstr(f, K[i])) return 1; return 0; }

/* ---- where a game is on ---- */
typedef struct { const Ev *e; char bc[8][48]; int nbc; char tm[2][3][48]; int ntm[2]; char ev[96]; } Want;
static void want_of(const Ev *e, Want *w) { memset(w, 0, sizeof *w); w->e = e;
  for (int i = 0; i < e->nbc; i++) { char f[96]; fold(e->bc[i], f, sizeof f); compact(f, w->bc[w->nbc], 48); if (strlen(w->bc[w->nbc]) >= 2) w->nbc++; }
  for (int s = 0; s < 2; s++) for (int k = 0; k < 3; k++) { const char *n = s ? e->home[k] : e->away[k]; if (!*n) continue; char f[96]; fold(n, f, sizeof f); compact(f, w->tm[s][w->ntm[s]], 48); if (strlen(w->tm[s][w->ntm[s]]) >= 4) w->ntm[s]++; }
  if (!e->home[0][0]) { char f[200]; fold(e->home[1], f, sizeof f); compact(f, w->ev, sizeof w->ev); } }
static int ch_hits(const Want *w, const char *name) { /* 2: a channel named after the game; 1: a channel that carries it; 0 */
  char f[300], c[300]; fold(name, f, sizeof f); compact(f, c, sizeof c); if (!c[0]) return 0;
  if (w->ntm[0] && w->ntm[1]) { int a = 0, h = 0; for (int k = 0; k < w->ntm[0]; k++) if (strstr(c, w->tm[0][k])) a = 1; for (int k = 0; k < w->ntm[1]; k++) if (strstr(c, w->tm[1][k])) h = 1; if (a && h) return 2; }
  if (w->ev[0] && strlen(w->ev) >= 6 && strstr(c, w->ev)) return 2;
  for (int i = 0; i < w->nbc; i++) if (!strcmp(c, w->bc[i])) return 1;
  return 0; }
typedef struct { StreamPartCb part; StreamDoneCb done; void *ud; int idx, pending, total, merge; StreamGroup ig, acc; } Fwd; /* merge: one list, given whole each time it grows (the player's Sources: a group is replaced by each part) */ /* ig: the IPTV lists' channels, handed over on the next frame */
static void fwd_merge(Fwd *f, StreamGroup *g, int first) { /* g's streams into the one list (first: at its top), then the whole list handed over */
  if (g && g->n) { Stream *m = realloc(f->acc.items, sizeof(Stream) * (size_t)(f->acc.n + g->n)); if (m) { f->acc.items = m; if (first) { memmove(m + g->n, m, sizeof(Stream) * (size_t)f->acc.n); memcpy(m, g->items, sizeof(Stream) * (size_t)g->n); } else memcpy(m + f->acc.n, g->items, sizeof(Stream) * (size_t)g->n); f->acc.n += g->n; } }
  if (g) free(g->items); if (!f->acc.n) return; StreamGroup c; memset(&c, 0, sizeof c); cpy(c.name, sizeof c.name, T("Where it's on")); c.items = malloc(sizeof(Stream) * (size_t)f->acc.n); if (!c.items) return; memcpy(c.items, f->acc.items, sizeof(Stream) * (size_t)f->acc.n); c.n = f->acc.n; f->total = 1; if (f->part) f->part(&c, 0, f->ud); else free(c.items); }
static void fwd_part(StreamGroup *g, int gi, void *ud) { Fwd *f = ud; (void)gi; if (g) fprintf(stderr, "[sports] %s: %d stream(s)\n", g->name[0] ? g->name : "an addon", g->n); if (f->merge) { fwd_merge(f, g, 1); return; } if (g && g->n) f->total++; int at = f->idx < 1 ? 1 : f->idx; f->idx = at + 1; if (f->part) f->part(g, at, f->ud); else if (g) free(g->items); }
static void fwd_done(int total, void *ud) { Fwd *f = ud; (void)total; if (--f->pending > 0) return; if (f->done) f->done(f->total, f->ud); free(f->acc.items); free(f); }
static void iptv_answer(int st, const unsigned char *b, size_t n, void *ud) { (void)st; (void)b; (void)n; Fwd *f = ud; if (f->ig.n && f->merge) { StreamGroup g = f->ig; memset(&f->ig, 0, sizeof f->ig); fwd_merge(f, &g, 0); } else if (f->ig.n) { StreamGroup g = f->ig; memset(&f->ig, 0, sizeof f->ig); f->total++; if (f->part) f->part(&g, 0, f->ud); else free(g.items); } fwd_done(0, ud); }
unsigned sports_streams(const char *id, StreamPartCb part, StreamDoneCb done, void *ud, int merge) {
  static unsigned tok = 0x5f000000u; Fwd *f = calloc(1, sizeof *f); if (!f) { if (done) done(0, ud); return ++tok; } f->part = part; f->done = done; f->ud = ud; f->pending = 1; f->merge = merge;
  int li = atoi(id + 6); const char *eid = strchr(id + 6, ':'); const Ev *e = NULL; if (eid) for (int i = 0; i < nE; i++) if (E[i].lg == li && !strcmp(E[i].id, eid + 1)) e = &E[i];
  if (!e) { fprintf(stderr, "[sports] %s: not in today's games\n", id); net_file("", iptv_answer, f); return ++tok; }
  Want w; want_of(e, &w);
  /* the IPTV lists' channels (all of them, whatever list is picked in Live TV) */
  Stream got[24]; int ng = 0, ng2 = 0; Stream named[24];
  for (int g = 0, nG = iptv_groups(); g < nG; g++) { const char *t; const LiveCh *ch; int cn = iptv_group(g, &t, &ch);
    for (int k = 0; k < cn; k++) { int h = ch_hits(&w, ch[k].name); if (!h) continue; Stream *s = h == 2 ? (ng2 < 24 ? &named[ng2++] : NULL) : (ng < 24 ? &got[ng++] : NULL); if (!s) continue;
      memset(s, 0, sizeof *s); cpy(s->addon, sizeof s->addon, "IPTV"); cpy(s->name, sizeof s->name, t); cpy(s->title, sizeof s->title, ch[k].name); cpy(s->url, sizeof s->url, iptv_group_url(g, k)); } }
  int n = ng2 + ng; if (n) { StreamGroup sg; memset(&sg, 0, sizeof sg); cpy(sg.name, sizeof sg.name, "IPTV"); sg.items = calloc((size_t)n, sizeof(Stream));
    if (sg.items) { memcpy(sg.items, named, sizeof(Stream) * (size_t)ng2); memcpy(sg.items + ng2, got, sizeof(Stream) * (size_t)ng); sg.n = n; f->ig = sg; f->idx = 1; } } /* (the ones named after the game first; IPTV first among the groups) */
  /* the addons' live channels: each one's own streams asked (a few at most) */
  const LiveCh *ac[6]; int na = live_addon_matches(&w, (int (*)(const void *, const char *))ch_hits, ac, 6);
  for (int i = 0; i < na; i++) { f->pending++; sb_streams(ac[i]->type[0] ? ac[i]->type : "tv", ac[i]->id, fwd_part, fwd_done, f); }
  /* the sports addons' events named after the game (Sports Streams and the like): their own streams */
  int nx = 0; for (int i = 0; i < nAE && nx < 4; i++) if (ch_hits(&w, AE[i].name) == 2) { int dup = 0; for (int k = 0; k < i; k++) if (!strcmp(AE[k].id, AE[i].id)) dup = 1; if (dup) continue; nx++; f->pending++; sb_streams(AE[i].type, AE[i].id, fwd_part, fwd_done, f); }
  fprintf(stderr, "[sports] %s: %d IPTV channel(s), %d addon channel(s), %d addon event(s)\n", e->title, n, na, nx);
  net_file("", iptv_answer, f); /* (answered on the next frame, never inside this call) */
  return ++tok; }
