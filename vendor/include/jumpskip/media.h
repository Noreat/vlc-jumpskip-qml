#ifndef JUMPSKIP_MEDIA_H
#define JUMPSKIP_MEDIA_H

#include <stdbool.h>

/*
 * Identity of a movie or episode. Everything is owned by the caller and must
 * be released with js_media_free().
 */
typedef struct {
    char  *title;        /* normalized title, NULL when unknown */
    int    year;         /* 0 when unknown */
    int    season;       /* 0 when unknown, 1-based */
    int    episode;      /* 0 when unknown, 1-based */
    char  *imdb;         /* "tt1234567" or NULL */
    long   tmdb;         /* 0 when unknown */
    long   tvdb;         /* 0 when unknown */
    long   mal;          /* 0 when unknown */
    bool   is_tv;
    double duration;     /* seconds, 0 when unknown */
} js_media;

void js_media_init(js_media *media);
void js_media_free(js_media *media);

/*
 * Parses a file path (and optional display title) into a media identity.
 * Recognized patterns include S01E02, 1x02, "Season 1"/"Episode 2" folders,
 * release years and IMDb ids (tt1234567). Returns 0 on success, -1 when no
 * usable identity could be derived.
 */
int js_identify_path(const char *path, const char *display_title, js_media *out);

/*
 * Builds the canonical cache key, for example:
 *   "imdb=tt1234567&s=1&e=2&tv=1"
 *   "title=the%20expanse&y=2015&s=1&e=2&tv=1"
 * Returns NULL when neither ids nor a title are available. Caller frees.
 */
char *js_media_key(const js_media *media);

#endif
