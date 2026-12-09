/* Luma's built-in catalog from TMDB (core/tmdbcat.c): served as a local addon, on this device only */
#ifndef SB_TMDBCAT_H
#define SB_TMDBCAT_H
#include <stddef.h>
void  tmdbcat_tick(void);                          /* main thread, each frame: the language, the genres, its place in the addon list */
char *tmdbcat_http(const char *path);              /* (server's threads) the answer to "/cat<path>" (malloc'd JSON), NULL: not found */
int   tmdbcat_url(const char *suffix, char *out, size_t cap); /* its local address + suffix ("/catalog/movie/tmdb.trending.json") */
typedef struct { int tmdb, year, nnames; char name[6][160]; } TmdbTitles;
int   tmdbcat_titles(const char *type, const char *imdb, TmdbTitles *out); /* (blocking) a title's TMDB id, year and names: 0 unknown */
#endif
