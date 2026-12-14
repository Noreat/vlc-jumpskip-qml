#ifndef JUMPSKIP_RESOLVE_H
#define JUMPSKIP_RESOLVE_H

#include <stdbool.h>

#include "jumpskip/media.h"

typedef struct {
    const char *tmdb_key;   /* optional, improves matching and gives tvdb ids */
    int         timeout_sec;
} js_resolve_config;

void js_resolve_config_init(js_resolve_config *config);

/*
 * Fills media->imdb (and tmdb/tvdb when available) by searching Cinemeta and
 * optionally TMDb. Returns 0 when the media has an imdb id afterwards, -1 when
 * resolution failed or was not possible. Never changes title/season/episode.
 */
int js_resolve_media(js_media *media, const js_resolve_config *config);

/* Removes release tags/quality markers from a title. Caller frees. */
char *js_title_clean(const char *title);

/*
 * Scores a candidate title against a query plus optional release years.
 * 100 = exact, 85 = prefix, up to 75 = token overlap, -100 = year conflict.
 * Exposed for tests.
 */
int js_title_score(const char *query, const char *name,
                   int query_year, int candidate_year, bool is_tv);

#endif
