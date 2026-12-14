#ifndef JUMPSKIP_CONFIG_H
#define JUMPSKIP_CONFIG_H

#include <stdbool.h>

#include "jumpskip/providers.h"

typedef struct {
    char *cache_dir;      /* NULL = platform default */

    int   ttl_days;       /* lifetime of entries with segments */
    int   empty_ttl_days; /* lifetime of entries without segments */
    int   max_entries;    /* 0 = unlimited */
    int   max_age_days;   /* 0 = unlimited */

    bool   auto_skip;     /* used by jumpskipd */
    double epsilon;       /* seconds added around segment boundaries */

    js_provider_config providers;
} js_config;

void js_config_init(js_config *config);
void js_config_free(js_config *config);

/*
 * Reads an INI file:
 *   [cache]   dir, ttl_days, empty_ttl_days, max_entries, max_age_days
 *   [providers] theintrodb_key, introdb_key, skipdb_key, tmdb_key,
 *               priority_tv, priority_movie, priority_anime, timeout_sec
 *   [skip]    auto_skip, epsilon
 * Missing files are not an error; defaults stay in place. Returns 0 on
 * success, -1 on read/parse errors.
 */
int js_config_load(js_config *config, const char *path);

/* ~/.config/vlc-jumpskip/config.ini (or $XDG_CONFIG_HOME). Caller frees. */
char *js_config_default_path(void);

#endif
