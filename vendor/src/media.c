/*
 * Media identification: derives a canonical identity from a file path.
 * No external dependencies, C99 only.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "jumpskip/media.h"

#include "jumpskip/util.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ------------------------------------------------------------------ */
/* small character helpers (locale independent)                       */
/* ------------------------------------------------------------------ */

static bool media_is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool media_is_alnum(char c)
{
    return media_is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool media_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static char media_lower(char c)
{
    if (c >= 'A' && c <= 'Z')
        return (char)(c - 'A' + 'a');
    return c;
}

static int media_upper_year(void)
{
    time_t now = time(NULL);
    struct tm *local;

    if (now == (time_t)-1)
        return 2100;
    local = localtime(&now);
    if (!local)
        return 2100;
    return local->tm_year + 1900 + 1;
}

/* ------------------------------------------------------------------ */
/* pattern scanners                                                    */
/* ------------------------------------------------------------------ */

/*
 * Reads up to max_digits digits at *index into *value. Returns false when no
 * digit is present or the run is longer than max_digits.
 */
static bool media_parse_digits(const char *text, size_t length, size_t *index,
                                size_t max_digits, int *value)
{
    size_t start = *index;
    int result = 0;

    while (*index < length && media_is_digit(text[*index])) {
        if (*index - start >= max_digits)
            return false;
        result = result * 10 + (text[*index] - '0');
        (*index)++;
    }
    if (*index == start)
        return false;
    *value = result;
    return true;
}

/* S01E02 / s1e2 */
static bool media_find_season_episode(const char *text, size_t length,
                                      size_t *start, size_t *end,
                                      int *season, int *episode)
{
    for (size_t i = 0; i < length; i++) {
        size_t cursor;
        int sn = 0;
        int ep = 0;

        if (media_lower(text[i]) != 's')
            continue;
        if (i > 0 && media_is_alnum(text[i - 1]))
            continue;
        cursor = i + 1;
        if (!media_parse_digits(text, length, &cursor, 3, &sn))
            continue;
        if (cursor >= length || media_lower(text[cursor]) != 'e')
            continue;
        cursor++;
        if (!media_parse_digits(text, length, &cursor, 3, &ep))
            continue;
        if (sn <= 0 || ep <= 0)
            continue;
        *start = i;
        *end = cursor;
        *season = sn;
        *episode = ep;
        return true;
    }
    return false;
}

/* 1x02 */
static bool media_find_cross_episode(const char *text, size_t length,
                                      size_t *start, size_t *end,
                                      int *season, int *episode)
{
    for (size_t i = 0; i < length; i++) {
        size_t cursor;
        int sn = 0;
        int ep = 0;

        if (!media_is_digit(text[i]))
            continue;
        if (i > 0 && media_is_alnum(text[i - 1]))
            continue;
        cursor = i;
        if (!media_parse_digits(text, length, &cursor, 3, &sn))
            continue;
        if (cursor >= length || media_lower(text[cursor]) != 'x')
            continue;
        cursor++;
        if (!media_parse_digits(text, length, &cursor, 3, &ep))
            continue;
        if (sn <= 0 || ep <= 0)
            continue;
        *start = i;
        *end = cursor;
        *season = sn;
        *episode = ep;
        return true;
    }
    return false;
}

/* A four digit release year in [1888, max_year] at a word boundary. */
static bool media_find_year(const char *text, size_t length, int max_year,
                            size_t *start, size_t *end, int *year)
{
    for (size_t i = 0; i + 4 <= length; i++) {
        size_t cursor = i;
        size_t digits = 0;
        int value = 0;

        if (!media_is_digit(text[i]))
            continue;
        if (i > 0 && media_is_alnum(text[i - 1]))
            continue;
        while (cursor < length && media_is_digit(text[cursor]) && digits < 5) {
            value = value * 10 + (text[cursor] - '0');
            digits++;
            cursor++;
        }
        if (digits != 4)
            continue;
        if (cursor < length && media_is_alnum(text[cursor]))
            continue;
        if (value < 1888 || value > max_year)
            continue;
        *start = i;
        *end = cursor;
        *year = value;
        return true;
    }
    return false;
}

/* tt followed by at least seven digits, at a word boundary. */
static bool media_find_imdb(const char *text, size_t length, size_t *start, size_t *end)
{
    for (size_t i = 0; i < length; i++) {
        size_t cursor;
        size_t digits = 0;

        if (media_lower(text[i]) != 't')
            continue;
        if (i + 1 >= length || media_lower(text[i + 1]) != 't')
            continue;
        if (i > 0 && media_is_alnum(text[i - 1]))
            continue;
        cursor = i + 2;
        while (cursor < length && media_is_digit(text[cursor])) {
            digits++;
            cursor++;
        }
        if (digits < 7)
            continue;
        *start = i;
        *end = cursor;
        return true;
    }
    return false;
}

/*
 * "Season 2" / "Episode 3" style markers. The last occurrence wins, so a
 * nested structure like "Show/Season 2/Season 2" resolves to the closest one.
 */
static bool media_find_word_number(const char *text, size_t length, const char *word,
                                   size_t *start, size_t *end, int *value)
{
    size_t word_length = strlen(word);
    bool found = false;
    size_t found_start = 0;
    size_t found_end = 0;
    int found_value = 0;

    for (size_t i = 0; i + word_length <= length; i++) {
        size_t cursor;
        int number = 0;
        bool match = true;

        if (i > 0 && media_is_alnum(text[i - 1]))
            continue;
        for (size_t k = 0; k < word_length; k++) {
            if (media_lower(text[i + k]) != word[k]) {
                match = false;
                break;
            }
        }
        if (!match)
            continue;
        if (i + word_length < length && media_is_alnum(text[i + word_length]))
            continue;
        cursor = i + word_length;
        while (cursor < length &&
               (media_is_space(text[cursor]) || text[cursor] == '.' ||
                text[cursor] == '_' || text[cursor] == '-' ||
                text[cursor] == ':' || text[cursor] == '/' ||
                text[cursor] == '\\')) {
            cursor++;
        }
        if (!media_parse_digits(text, length, &cursor, 3, &number))
            continue;
        if (number <= 0)
            continue;
        found = true;
        found_start = i;
        found_end = cursor;
        found_value = number;
        i = cursor;
    }
    if (!found)
        return false;
    *start = found_start;
    *end = found_end;
    *value = found_value;
    return true;
}

/* "03 - Name" / "03.Name": a bare leading episode number. */
static bool media_find_leading_number(const char *text, size_t length, size_t *end, int *value)
{
    size_t cursor = 0;
    int number = 0;

    if (!media_parse_digits(text, length, &cursor, 3, &number))
        return false;
    if (number <= 0)
        return false;
    if (cursor < length) {
        char c = text[cursor];
        if (!(media_is_space(c) || c == '.' || c == '_' || c == '-'))
            return false;
    }
    *end = cursor;
    *value = number;
    return true;
}

/* ------------------------------------------------------------------ */
/* title cleanup                                                       */
/* ------------------------------------------------------------------ */

static bool media_is_separator(char c)
{
    return c == '-' || c == ':' || c == ';' || c == ',' || c == '|' || c == '~';
}

/*
 * Turns "The.Expanse__" into "The Expanse": separators become spaces, runs of
 * whitespace collapse, leading/trailing punctuation is dropped. Returns NULL
 * for empty input or allocation failure.
 */
static char *media_clean_title(const char *text, size_t length)
{
    char *buffer;
    size_t out = 0;
    size_t begin;
    size_t finish;
    bool pending_space = false;

    if (!text)
        return NULL;
    buffer = malloc(length + 1);
    if (!buffer)
        return NULL;
    for (size_t i = 0; i < length; i++) {
        char c = text[i];

        if (c == '.' || c == '_')
            c = ' ';
        if (media_is_space(c)) {
            if (out > 0)
                pending_space = true;
            continue;
        }
        if (pending_space) {
            buffer[out++] = ' ';
            pending_space = false;
        }
        buffer[out++] = c;
    }
    buffer[out] = '\0';

    begin = 0;
    while (begin < out && (buffer[begin] == ' ' || media_is_separator(buffer[begin])))
        begin++;
    finish = out;
    while (finish > begin &&
           (buffer[finish - 1] == ' ' || media_is_separator(buffer[finish - 1]) ||
            buffer[finish - 1] == '(' || buffer[finish - 1] == '[' ||
            buffer[finish - 1] == '{' || buffer[finish - 1] == '<' ||
            buffer[finish - 1] == '"' || buffer[finish - 1] == '\''))
        finish--;
    if (finish == begin) {
        free(buffer);
        return NULL;
    }
    if (begin > 0)
        memmove(buffer, buffer + begin, finish - begin);
    buffer[finish - begin] = '\0';
    return buffer;
}

static bool media_title_usable(const char *title)
{
    return title != NULL && strlen(title) >= 2;
}

/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */

void js_media_init(js_media *media)
{
    if (!media)
        return;
    memset(media, 0, sizeof(*media));
}

void js_media_free(js_media *media)
{
    if (!media)
        return;
    free(media->title);
    free(media->imdb);
    memset(media, 0, sizeof(*media));
}

int js_identify_path(const char *path, const char *display_title, js_media *out)
{
    static const char *const extensions[] = {
        "mkv", "mp4", "avi", "m4v", "ts", "webm", "mov",
        "wmv", "mpg", "mpeg", "flv", "m2ts",
    };
    const char *name;
    const char *dot;
    char *stem;
    char *dirs = NULL;
    char *title = NULL;
    size_t path_length;
    size_t name_start = 0;
    size_t name_length;
    size_t stem_length;
    size_t cut;
    size_t cut_end;
    bool cut_set = false;
    bool is_tv = false;
    int season = 0;
    int episode = 0;
    int year = 0;
    int max_year = media_upper_year();
    bool has_year = false;
    bool has_imdb = false;
    size_t imdb_start = 0;
    size_t imdb_end = 0;

    if (!out)
        return -1;
    js_media_init(out);
    if (!path)
        path = "";
    path_length = strlen(path);

    for (size_t i = 0; i < path_length; i++) {
        if (path[i] == '/' || path[i] == '\\')
            name_start = i + 1;
    }
    name = path + name_start;
    name_length = path_length - name_start;

    /* Strip a known media extension, if any. */
    stem_length = name_length;
    dot = strrchr(name, '.');
    if (dot && dot != name) {
        for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++) {
            if (js_str_ieq(dot + 1, extensions[i])) {
                stem_length = (size_t)(dot - name);
                break;
            }
        }
    }

    stem = malloc(stem_length + 1);
    if (!stem)
        return -1;
    memcpy(stem, name, stem_length);
    stem[stem_length] = '\0';

    if (name_start > 0) {
        dirs = malloc(name_start + 1);
        if (!dirs) {
            free(stem);
            return -1;
        }
        memcpy(dirs, path, name_start);
        dirs[name_start] = '\0';
    }

    cut = stem_length;
    cut_end = stem_length;

    /* Numeric episode markers first: SxxExx and 1x02. */
    {
        size_t marker_start = 0;
        size_t marker_end = 0;
        int sn = 0;
        int ep = 0;

        if (media_find_season_episode(stem, stem_length, &marker_start, &marker_end, &sn, &ep) ||
            media_find_cross_episode(stem, stem_length, &marker_start, &marker_end, &sn, &ep)) {
            season = sn;
            episode = ep;
            is_tv = true;
            cut = marker_start;
            cut_end = marker_end;
            cut_set = true;
        }
    }

    /* Then "Season 1" / "Episode 2" wording inside the filename. */
    if (!cut_set) {
        size_t word_start = 0;
        size_t word_end = 0;
        int word_value = 0;

        if (media_find_word_number(stem, stem_length, "season", &word_start, &word_end, &word_value)) {
            season = word_value;
            is_tv = true;
            cut = word_start;
            cut_end = word_end;
            cut_set = true;
        }
        if (media_find_word_number(stem, stem_length, "episode", &word_start, &word_end, &word_value)) {
            episode = word_value;
            is_tv = true;
            if (!cut_set || word_start < cut) {
                cut = word_start;
                cut_end = word_end;
                cut_set = true;
            }
        }
    }

    /* Folder based hints: "Show/Season 2/...". */
    if (dirs) {
        size_t dir_length = strlen(dirs);
        size_t word_start = 0;
        size_t word_end = 0;
        int word_value = 0;

        if (season == 0 &&
            media_find_word_number(dirs, dir_length, "season", &word_start, &word_end, &word_value)) {
            season = word_value;
            is_tv = true;
        }
        if (episode == 0 &&
            media_find_word_number(dirs, dir_length, "episode", &word_start, &word_end, &word_value)) {
            episode = word_value;
            is_tv = true;
        }
    }

    /*
     * "Show/Season 2/03 - Name.mkv": a leading number is an episode only when
     * the season is already known, otherwise "2012.mkv" would become episode 0.
     */
    if (season > 0 && episode == 0) {
        size_t number_end = 0;
        int number = 0;

        if (media_find_leading_number(stem, stem_length, &number_end, &number)) {
            episode = number;
            is_tv = true;
            if (!cut_set || 0 < cut) {
                cut = 0;
                cut_end = number_end;
                cut_set = true;
            }
        }
    }

    /* Year and IMDb id are title markers too. */
    {
        size_t marker_start = 0;
        size_t marker_end = 0;
        int value = 0;

        if (media_find_year(stem, stem_length, max_year, &marker_start, &marker_end, &value)) {
            year = value;
            has_year = true;
            if (!cut_set || marker_start < cut) {
                cut = marker_start;
                cut_end = marker_end;
                cut_set = true;
            }
        }
        if (media_find_imdb(stem, stem_length, &marker_start, &marker_end)) {
            has_imdb = true;
            imdb_start = marker_start;
            imdb_end = marker_end;
            if (!cut_set || marker_start < cut) {
                cut = marker_start;
                cut_end = marker_end;
                cut_set = true;
            }
        }
    }

    /* Title: text before the first marker. */
    if (cut_set) {
        title = media_clean_title(stem, cut);
        if (!media_title_usable(title) && cut == 0) {
            size_t after = cut_end;

            while (after < stem_length &&
                   (media_is_space(stem[after]) || stem[after] == '.' ||
                    stem[after] == '_' || stem[after] == '-' ||
                    stem[after] == ':')) {
                after++;
            }
            free(title);
            title = media_clean_title(stem + after, stem_length - after);
        }
    } else {
        title = media_clean_title(stem, stem_length);
    }

    /* Fall back to the display title, then to the raw stem. */
    if (!media_title_usable(title)) {
        free(title);
        title = media_clean_title(display_title, display_title ? strlen(display_title) : 0);
    }
    if (!media_title_usable(title)) {
        free(title);
        title = media_clean_title(stem, stem_length);
    }
    if (!media_title_usable(title)) {
        free(title);
        title = NULL;
    }

    if (has_imdb) {
        size_t id_length = imdb_end - imdb_start;
        char *id = malloc(id_length + 1);

        if (id) {
            for (size_t i = 0; i < id_length; i++)
                id[i] = media_lower(stem[imdb_start + i]);
            id[id_length] = '\0';
            out->imdb = id;
        }
    }

    out->title = title;
    out->year = has_year ? year : 0;
    out->season = season;
    out->episode = episode;
    out->is_tv = is_tv;

    free(stem);
    free(dirs);

    if (!out->title && !out->imdb) {
        js_media_free(out);
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* canonical key                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    char  *data;
    size_t length;
    size_t capacity;
    bool   failed;
} key_buffer;

static void key_buffer_init(key_buffer *buffer)
{
    buffer->data = NULL;
    buffer->length = 0;
    buffer->capacity = 0;
    buffer->failed = false;
}

static bool key_reserve(key_buffer *buffer, size_t extra)
{
    size_t needed;
    size_t capacity;
    char *data;

    if (buffer->failed)
        return false;
    needed = buffer->length + extra + 1;
    if (needed <= buffer->capacity)
        return true;
    capacity = buffer->capacity ? buffer->capacity : 64;
    while (capacity < needed)
        capacity *= 2;
    data = realloc(buffer->data, capacity);
    if (!data) {
        buffer->failed = true;
        return false;
    }
    buffer->data = data;
    buffer->capacity = capacity;
    return true;
}

static void key_append_n(key_buffer *buffer, const char *text, size_t length)
{
    if (length == 0)
        return;
    if (!key_reserve(buffer, length))
        return;
    memcpy(buffer->data + buffer->length, text, length);
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
}

static void key_append(key_buffer *buffer, const char *text)
{
    key_append_n(buffer, text, strlen(text));
}

static void key_appendf(key_buffer *buffer, const char *fmt, ...)
{
    va_list ap;
    va_list copy;
    int needed;
    char *chunk;

    if (buffer->failed)
        return;
    va_start(ap, fmt);
    va_copy(copy, ap);
    needed = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (needed > 0) {
        chunk = malloc((size_t)needed + 1);
        if (!chunk) {
            buffer->failed = true;
        } else {
            vsnprintf(chunk, (size_t)needed + 1, fmt, ap);
            key_append_n(buffer, chunk, (size_t)needed);
            free(chunk);
        }
    } else if (needed < 0) {
        buffer->failed = true;
    }
    va_end(ap);
}

static void key_append_lower(key_buffer *buffer, const char *text)
{
    for (const char *p = text; *p; p++) {
        char c = media_lower(*p);
        key_append_n(buffer, &c, 1);
    }
}

/* Percent-encodes everything outside [a-z0-9-]; hex digits are uppercase. */
static void key_append_percent(key_buffer *buffer, const char *text)
{
    static const char hex[] = "0123456789ABCDEF";

    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        unsigned char c = (unsigned char)media_lower((char)*p);

        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') {
            key_append_n(buffer, (const char *)&c, 1);
        } else {
            char encoded[3];

            encoded[0] = '%';
            encoded[1] = hex[c >> 4];
            encoded[2] = hex[c & 0x0F];
            key_append_n(buffer, encoded, 3);
        }
    }
}

char *js_media_key(const js_media *media)
{
    key_buffer buffer;
    bool has_imdb;
    bool has_tmdb;
    bool has_tvdb;
    bool has_mal;
    bool has_title;
    bool first = true;
    int is_tv;

    if (!media)
        return NULL;
    has_imdb = media->imdb != NULL && media->imdb[0] != '\0';
    has_tmdb = media->tmdb > 0;
    has_tvdb = media->tvdb > 0;
    has_mal = media->mal > 0;
    has_title = media->title != NULL && media->title[0] != '\0';

    if (!has_imdb && !has_tmdb && !has_tvdb && !has_mal && !has_title)
        return NULL;

    is_tv = media->is_tv ? 1 : 0;
    key_buffer_init(&buffer);

    if (has_imdb || has_tmdb || has_tvdb || has_mal) {
        if (has_imdb) {
            key_append(&buffer, "imdb=");
            key_append_lower(&buffer, media->imdb);
            first = false;
        }
        if (has_tmdb) {
            if (!first)
                key_append(&buffer, "&");
            key_appendf(&buffer, "tmdb=%ld", media->tmdb);
            first = false;
        }
        if (has_tvdb) {
            if (!first)
                key_append(&buffer, "&");
            key_appendf(&buffer, "tvdb=%ld", media->tvdb);
            first = false;
        }
        if (has_mal) {
            if (!first)
                key_append(&buffer, "&");
            key_appendf(&buffer, "mal=%ld", media->mal);
            first = false;
        }
        key_appendf(&buffer, "&s=%d&e=%d&tv=%d", media->season, media->episode, is_tv);
    } else {
        key_append(&buffer, "title=");
        key_append_percent(&buffer, media->title);
        key_appendf(&buffer, "&y=%d&s=%d&e=%d&tv=%d",
                    media->year, media->season, media->episode, is_tv);
    }

    if (buffer.failed) {
        free(buffer.data);
        return NULL;
    }
    return buffer.data;
}
