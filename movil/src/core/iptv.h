/* IPTV (Luma): channels from M3U / M3U8 lists and Xtream Codes accounts, beside the addons' live catalogs.
   - The sources are kept on this device (store "iptv"); each can be turned off or removed.
   - A worker thread fetches every source that is on (at the start, every 6 hours, and at once after a change), parses
     it into groups of channels (M3U: group-title; Xtream: its live categories) and hands them to the main thread.
   - live.c shows each group as a live catalog; a channel's id is "iptv:<source>:<key>", and asking for its streams
     (core/stremio.c) answers with its own address, so the player, the previews and channel switching work as for any
     addon's channel.
   - The phone pages (core/httpd.c, "/iptv") add, list, turn on/off and remove sources: the TV shows their QR, the
     phone opens them in its own browser. Those calls come from the server's thread: they only touch this module's
     own list, under its lock. */
#ifndef SB_IPTV_H
#define SB_IPTV_H
#include <stddef.h>
#include "core/live.h"
#include "core/stremio.h"

void iptv_tick(void);                   /* main thread, once a frame (from live_tick): loads, saves, swaps new channels in */
unsigned iptv_gen(void);                /* goes up whenever the channels change */
int  iptv_groups(void);                 /* groups of channels loaded, over every source that is on */
int  iptv_group(int g, const char **title, const LiveCh **ch); /* one of them: its channel count */
const char *iptv_group_src(int g, const char **raw); /* the list a group comes from (its id), and the group's own name there */
const char *iptv_group_url(int g, int k); /* a channel's address (Sports) */
int  iptv_is(const char *id);           /* a channel of ours ("iptv:...") */
unsigned iptv_streams(const char *id, StreamPartCb part, StreamDoneCb done, void *ud); /* its stream, answered on the next frame */
void iptv_refresh(int force);         /* 0: the daily fetch when due; 1: due or new lists; 2: every list now */
void iptv_update_now(void);           /* Update now (Settings > IPTV lists) */
long long iptv_updated_at(void);      /* when the lists on were fetched (the oldest; 0: never) */
int  iptv_updating(void);             /* lists being read or fetched now */           /* fetch again (force: now; else when 6 hours have passed) */
int  iptv_count(void);                  /* how many sources there are */

/* the guide (XMLTV: Xtream's own, an M3U's url-tvg, or an address given with the list), main thread */
typedef struct { char title[100]; double start, stop; } IptvProg;
int  iptv_epg(const char *id, IptvProg *now, IptvProg *next);   /* 1 now, 2 next, 3 both, 0 no guide for it */
/* the same as words: "Title  ·  14:00–15:00", progress 0..1 (-1 none), "Next 15:00  Title" */
int  iptv_epg_lines(const char *id, char *nowLine, size_t ncap, float *progress, char *nextLine, size_t xcap);

/* the phone pages' side (any thread) */
char *iptv_list_json(void);             /* the sources without their passwords: [{id,name,kind,on,n,err,busy}] (malloc'd) */
int  iptv_add(const char *kind, const char *name, const char *url, const char *user, const char *pass, const char *epg); /* kind "m3u" (url) or "xtream" (url = server); epg: a guide address (optional); 1 = added */
int  iptv_remove(const char *id);
int  iptv_toggle(const char *id);

/* Xtream's films and series as a local addon (served by core/httpd.c under /iptv/addon; listed by core/stremio.c) */
unsigned iptv_vod_gen(void);
int   iptv_vod_any(void);
char *iptv_addon_http(const char *path);     /* the answer to an addon request (malloc'd JSON), NULL: not found */
#include "cJSON.h"
cJSON *iptv_addon_entry(unsigned *gen);       /* the addon's entry for the app's list (main thread; NULL: none) */
/* a phone's lists to the TV it is linked to (Cast) */
cJSON *iptv_export(void);                     /* every source with its password (only for the home network) */
int   iptv_import(const cJSON *lists);        /* the TV takes them in: how many were new */
int   iptv_send_to_tv(void);                  /* (server's thread) the phone sends them now: 1 sent, 0 no TV linked */
int   cast_send_iptv(void);                   /* the phone's cast link (1 sent, 0 not linked, -1 not a phone) */
#endif
