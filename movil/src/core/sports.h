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
unsigned sports_streams(const char *id, StreamPartCb part, StreamDoneCb done, void *ud); /* where a game is on */
int  sports_channel(const char *name);      /* a sports channel by its name */
int  sports_event_group(const char *title); /* an IPTV group of events (PPV, games) */
#endif
