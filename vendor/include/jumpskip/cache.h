#ifndef JUMPSKIP_CACHE_H
#define JUMPSKIP_CACHE_H

#include <stddef.h>
#include <stdint.h>

#include "jumpskip/media.h"
#include "jumpskip/segment.h"

/*
 * On-disk cache format (own format, independent of other tools):
 *
 *   {
 *     "schema": "vlc-jumpskip/1",
 *     "key": "imdb=tt1234567&s=1&e=2&tv=1",
 *     "media": { "title": "...", "year": 2015, "season": 1, "episode": 2,
 *                "imdb": "tt1234567", "tmdb": 0, "tvdb": 0, "mal": 0,
 *                "is_tv": true, "duration": 1420.5 },
 *     "fetched_at": 1797000000,
 *     "expires_at": 1799592000,
 *     "segments": [
 *       {"kind": "intro", "start": 10.0, "end": 40.0, "provider": "introdb"}
 *     ]
 *   }
 *
 * Every entry lives in its own file named "e-<fnv1a64 hex>.json" inside the
 * cache directory. No shared index file is used, so a corrupt file only
 * affects one entry and concurrent writers cannot corrupt the whole cache.
 */

typedef struct {
    char        *key;
    js_media     media;
    js_segment  *segments;
    size_t       segment_count;
    int64_t      fetched_at;
    int64_t      expires_at;
} js_entry;

typedef struct js_cache js_cache;

js_cache *js_cache_open(const char *dir);
void js_cache_close(js_cache *cache);
const char *js_cache_dir(const js_cache *cache);

/*
 * Looks up an entry for media.
 * Returns 1 for a fresh hit, 2 for a stale hit (caller may use it as a
 * fallback), 0 for a miss. On 1 and 2 out is filled and must be freed with
 * js_entry_free(); on 0 out is left untouched.
 */
int js_cache_lookup(js_cache *cache, const js_media *media, int64_t now, js_entry *out);

/* Writes the entry atomically (temporary file + rename). Returns 0 on success. */
int js_cache_store(js_cache *cache, const js_entry *entry);

/*
 * Deletes entries older than max_age_days (0 = no age limit) and keeps at most
 * max_entries files (0 = no limit), removing the oldest first. removed may be
 * NULL.
 */
int js_cache_prune(js_cache *cache, int max_entries, int max_age_days, int *removed);

/* Number of cache files currently present, or -1 on error. */
int js_cache_count(js_cache *cache);

/* Removes every entry. Returns the number of deleted files or -1 on error. */
int js_cache_clear(js_cache *cache);

void js_entry_init(js_entry *entry);
void js_entry_free(js_entry *entry);

/* Serialization helpers, also used by the CLI and the tests. */
char *js_entry_to_json(const js_entry *entry);
int js_entry_from_json(const char *json, size_t length, js_entry *out);

#endif
