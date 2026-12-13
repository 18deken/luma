/* Luma: Sports (core/sports.c): today's games of the leagues followed, as Live TV channels ("sport:..."), and where
   each one is on (the IPTV lists' channels and the addons' live channels that carry it or are named after it) */
#ifndef SB_SPORTS_H
#define SB_SPORTS_H
#include "core/stremio.h"
#include "core/live.h"
void sports_tick(void);                     /* main thread, each frame */
void sports_open(int on);                   /* Sports shown (the schedule kept fresh) or not */
int  sports_is_open(void);
unsigned sports_gen(void);                  /* changes when the schedule does */
int  sports_leagues(void);
const char *sports_league_name(int i);
int  sports_games(int league, LiveCh *out, int max); /* today's games (league -1: all), on now first, then to come, then over */
int  sports_is(const char *id);             /* "sport:" */
unsigned sports_streams(const char *id, StreamPartCb part, StreamDoneCb done, void *ud, int merge); /* merge: one list (the player's Sources) */ /* where a game is on */
int  sports_channel(const char *name);      /* a sports channel by its name */
int  sports_event_group(const char *title); /* an IPTV group of events (PPV, games) */
/* the score cards (Home's Scores row, the Scores page) */
#define SCORES_ALL_ID "__scores" /* the row's last card: the Scores page */
typedef struct { char id[64], title[96], home[48], away[48], homeLogo[300], awayLogo[300], sh[8], sa[8], detail[48], tv[40], when[16]; const char *league, *leagueLogo; int state, day, teams; long long start; double changedAt; } ScoreCard; /* state: 0 to come, 1 on now, 2 over */
int  sports_cards(int filter, ScoreCard *out, int max); /* filter: 0 all, 1 on now, 2 today, 3 tomorrow, 10 + n: league n */
int  sports_card(const char *id, ScoreCard *out);
int  sports_today_count(void);
int  sports_items(ItemList *out, int max);  /* Home's Scores row as cards ("See all" last) */
unsigned sports_list_gen(void);             /* changes when the games themselves do (not their scores) */
void sports_scores_seen(void);              /* the scores are on screen (each frame): asked every 30 s */
#endif
