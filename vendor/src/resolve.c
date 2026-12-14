#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "jumpskip/resolve.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "jsmn.h"
#include "jumpskip/http.h"
#include "jumpskip/util.h"

#define JS_RESOLVE_TOKENS   1024
#define JS_RESOLVE_TIMEOUT  6
#define JS_SCORE_THRESHOLD  60

/* Release/quality markers: the title ends in front of the first one. */
static const char *const release_tags[] = {
    "480p", "576p", "720p", "1080p", "2160p", "4320p", "4k", "uhd",
    "webrip", "web-dl", "webdl", "web", "bluray", "blu-ray", "brrip", "bdrip",
    "dvdrip", "dvd", "hdtv", "pdtv", "sdtv", "hdrip", "remux", "x264", "x265",
    "h264", "h265", "hevc", "avc", "xvid", "divx", "aac", "ac3", "eac3",
    "dts", "ddp", "dd5", "truehd", "atmos", "flac", "hdr", "hdr10", "sdr",
    "10bit", "8bit", "proper", "repack", "rerip", "internal", "extended",
    "uncut", "remastered", "multi", "dual", "german", "deutsch", "english",
    "subbed", "dubbed", "subs", "nf", "amzn", "dsnp", "hmax", "atvp",
    NULL,
};

typedef struct {
    char  name[256];
    char  imdb[32];
    long  tmdb;
    int   year;
} candidate;

static const char *base_url(const char *env_name, const char *fallback)
{
    const char *value = env_name ? getenv(env_name) : NULL;
    return value && *value ? value : fallback;
}

static char *url_encode(const char *text)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t length = strlen(text);
    char *out = malloc(length * 3 + 1);
    if (!out)
        return NULL;
    size_t pos = 0;
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)text[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out[pos++] = (char)c;
        } else {
            out[pos++] = '%';
            out[pos++] = hex[c >> 4];
            out[pos++] = hex[c & 0x0f];
        }
    }
    out[pos] = '\0';
    return out;
}

/* Writes lowercase words separated by single spaces. */
static void normalize_title(const char *text, char *out, size_t out_size)
{
    size_t pos = 0;
    bool space = false;
    for (const char *p = text; *p && pos + 1 < out_size; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c)) {
            if (space && pos > 0 && pos + 1 < out_size)
                out[pos++] = ' ';
            space = false;
            out[pos++] = (char)tolower(c);
        } else {
            space = true;
        }
    }
    out[pos] = '\0';
}

static bool year_conflict(int query_year, int candidate_year, bool is_tv)
{
    if (query_year <= 0 || candidate_year <= 0)
        return false;
    int limit = is_tv ? 0 : 1;
    return abs(query_year - candidate_year) > limit;
}

int js_title_score(const char *query, const char *name,
                   int query_year, int candidate_year, bool is_tv)
{
    if (!query || !name)
        return -100;
    char q[256], c[256];
    normalize_title(query, q, sizeof q);
    normalize_title(name, c, sizeof c);
    if (q[0] == '\0' || c[0] == '\0')
        return -100;
    if (year_conflict(query_year, candidate_year, is_tv))
        return -100;

    int score;
    if (strcmp(q, c) == 0) {
        score = 100;
    } else if (strncmp(c, q, strlen(q)) == 0 || strncmp(q, c, strlen(c)) == 0) {
        score = 85;
    } else {
        int query_tokens = 0, candidate_tokens = 0, matched = 0;
        const char *p = q;
        while (*p) {
            while (*p == ' ') p++;
            if (!*p) break;
            const char *end = strchr(p, ' ');
            size_t len = end ? (size_t)(end - p) : strlen(p);
            query_tokens++;
            char token[64];
            if (len < sizeof token) {
                memcpy(token, p, len);
                token[len] = '\0';
                const char *hay = c;
                while (*hay) {
                    while (*hay == ' ') hay++;
                    if (!*hay) break;
                    const char *hay_end = strchr(hay, ' ');
                    size_t hay_len = hay_end ? (size_t)(hay_end - hay) : strlen(hay);
                    if (hay_len == len && memcmp(hay, token, len) == 0) {
                        matched++;
                        break;
                    }
                    hay += hay_len;
                }
            }
            p += len;
        }
        const char *q2 = c;
        while (*q2) {
            while (*q2 == ' ') q2++;
            if (!*q2) break;
            candidate_tokens++;
            q2 = strchr(q2, ' ');
            if (!q2) break;
        }
        int total = query_tokens + candidate_tokens;
        score = total > 0 ? (75 * 2 * matched) / total : 0;
    }

    if (query_year > 0 && candidate_year > 0) {
        if (query_year == candidate_year)
            score += 10;
        else if (!is_tv)
            score += 5;
    }
    if (score > 100)
        score = 100;
    return score;
}

char *js_title_clean(const char *title)
{
    if (!title)
        return NULL;
    char *work = js_strdup(title);
    if (!work)
        return NULL;

    /* Drop bracketed noise: [Group], {edition} */
    for (char *p = work; *p; p++) {
        if (*p == '[' || *p == '{') {
            char close = *p == '[' ? ']' : '}';
            char *end = strchr(p, close);
            if (end) {
                memmove(p, end + 1, strlen(end + 1) + 1);
                p--;
            }
        }
    }

    /* Drop parentheses that only contain a year or a release tag. */
    for (char *p = work; *p; p++) {
        if (*p != '(')
            continue;
        char *end = strchr(p, ')');
        if (!end)
            continue;
        size_t inner_len = (size_t)(end - p - 1);
        if (inner_len >= 63)
            continue;
        char inner[64];
        memcpy(inner, p + 1, inner_len);
        inner[inner_len] = '\0';
        char *text = js_trim(inner);
        bool drop = false;
        if (strlen(text) == 4) {
            bool digits = true;
            for (const char *d = text; *d; d++)
                if (!isdigit((unsigned char)*d)) { digits = false; break; }
            int value = digits ? atoi(text) : 0;
            if (digits && value >= 1888 && value <= 2100)
                drop = true;
        }
        if (!drop) {
            for (int t = 0; release_tags[t]; t++) {
                if (js_str_ieq(text, release_tags[t])) {
                    drop = true;
                    break;
                }
            }
        }
        if (drop) {
            memmove(p, end + 1, strlen(end + 1) + 1);
            p--;
        }
    }

    for (char *p = work; *p; p++) {
        if (*p == '.' || *p == '_' || *p == '+')
            *p = ' ';
    }

    /* Cut at the first release tag (whole word, case-insensitive). */
    char lower[512];
    size_t len = strlen(work);
    if (len >= sizeof lower)
        len = sizeof lower - 1;
    for (size_t i = 0; i < len; i++)
        lower[i] = (char)tolower((unsigned char)work[i]);
    lower[len] = '\0';

    size_t cut = strlen(work);
    for (int t = 0; release_tags[t]; t++) {
        const char *found = lower;
        while ((found = strstr(found, release_tags[t])) != NULL) {
            size_t offset = (size_t)(found - lower);
            bool start_ok = offset == 0 || !isalnum((unsigned char)lower[offset - 1]);
            size_t end_offset = offset + strlen(release_tags[t]);
            bool end_ok = !isalnum((unsigned char)lower[end_offset]);
            if (start_ok && end_ok) {
                if (offset < cut)
                    cut = offset;
                break;
            }
            found += strlen(release_tags[t]);
        }
    }

    /* Cut at a standalone release year. */
    time_t now = time(NULL);
    struct tm *utc = gmtime(&now);
    int current_year = utc ? utc->tm_year + 1900 : 2100;
    for (size_t i = 0; i + 4 <= strlen(work); i++) {
        if (!isdigit((unsigned char)work[i]))
            continue;
        bool start_ok = i == 0 || !isdigit((unsigned char)work[i - 1]);
        bool end_ok = work[i + 4] == '\0' || !isdigit((unsigned char)work[i + 4]);
        if (!start_ok || !end_ok)
            continue;
        int value = atoi(work + i);
        if (value >= 1888 && value <= current_year + 1) {
            if (i < cut)
                cut = i;
            break;
        }
    }

    work[cut] = '\0';
    char *trimmed = js_trim(work);
    size_t out_len = strlen(trimmed);
    while (out_len > 0 && strchr("-:; ,|()[]", trimmed[out_len - 1]))
        trimmed[--out_len] = '\0';

    /* Collapse whitespace. */
    char *write = trimmed;
    bool space = false;
    for (char *read = trimmed; *read; read++) {
        if (isspace((unsigned char)*read)) {
            space = true;
        } else {
            if (space && write > trimmed)
                *write++ = ' ';
            space = false;
            *write++ = *read;
        }
    }
    *write = '\0';

    char *result = js_strdup(trimmed);
    free(work);
    return result;
}

/* ------------------------------------------------------------------ */
/* Minimal JSON access                                                 */
/* ------------------------------------------------------------------ */

static int token_skip(const jsmntok_t *tokens, int count, int index)
{
    if (index < 0 || index >= count)
        return count;
    const jsmntok_t *token = &tokens[index];
    int next = index + 1;
    if (token->type == JSMN_OBJECT) {
        for (int i = 0; i < token->size; i++) {
            next = token_skip(tokens, count, next);
            next = token_skip(tokens, count, next);
        }
    } else if (token->type == JSMN_ARRAY) {
        for (int i = 0; i < token->size; i++)
            next = token_skip(tokens, count, next);
    }
    return next;
}

static int object_field(const char *json, const jsmntok_t *tokens, int count,
                        int object, const char *key)
{
    if (object < 0 || object >= count || tokens[object].type != JSMN_OBJECT)
        return -1;
    size_t key_len = strlen(key);
    int next = object + 1;
    for (int i = 0; i < tokens[object].size; i++) {
        if (next >= count)
            return -1;
        const jsmntok_t *name = &tokens[next];
        int value = next + 1;
        if (name->type == JSMN_STRING &&
            (size_t)(name->end - name->start) == key_len &&
            memcmp(json + name->start, key, key_len) == 0)
            return value;
        next = token_skip(tokens, count, value);
    }
    return -1;
}

static bool token_string(const char *json, const jsmntok_t *tokens, int index,
                         char *out, size_t out_size)
{
    if (index < 0 || !out || out_size == 0 || tokens[index].type != JSMN_STRING)
        return false;
    size_t length = (size_t)(tokens[index].end - tokens[index].start);
    if (length >= out_size)
        length = out_size - 1;
    memcpy(out, json + tokens[index].start, length);
    out[length] = '\0';
    return true;
}

static long token_long(const char *json, const jsmntok_t *tokens, int index)
{
    if (index < 0 || tokens[index].type != JSMN_PRIMITIVE)
        return 0;
    char buffer[32];
    size_t length = (size_t)(tokens[index].end - tokens[index].start);
    if (length == 0 || length >= sizeof buffer)
        return 0;
    memcpy(buffer, json + tokens[index].start, length);
    buffer[length] = '\0';
    return strtol(buffer, NULL, 10);
}

static bool is_imdb_id(const char *value)
{
    if (!value || value[0] != 't' || value[1] != 't')
        return false;
    size_t digits = strlen(value + 2);
    if (digits < 7)
        return false;
    for (const char *p = value + 2; *p; p++)
        if (!isdigit((unsigned char)*p))
            return false;
    return true;
}

static int release_year(const char *text)
{
    if (!text)
        return 0;
    for (const char *p = text; *p; p++) {
        if (!isdigit((unsigned char)*p))
            continue;
        if (p != text && isdigit((unsigned char)p[-1]))
            continue;
        int value = atoi(p);
        if (value >= 1888 && value <= 2100)
            return value;
        while (isdigit((unsigned char)*p)) p++;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Candidate collection                                                */
/* ------------------------------------------------------------------ */

static void consider(candidate *best, int *best_score, const candidate *current,
                     const char *query, int query_year, bool is_tv)
{
    int score = js_title_score(query, current->name, query_year, current->year, is_tv);
    js_log(JS_LOG_DEBUG, "candidate '%s' (%d) score=%d", current->name, current->year, score);
    if (score > *best_score) {
        *best = *current;
        *best_score = score;
    }
}

static int gather_candidates(const char *json, size_t length, const char *array_key,
                             const char *name_key, const char *year_key,
                             candidate *list, int max)
{
    jsmn_parser parser;
    jsmntok_t tokens[JS_RESOLVE_TOKENS];
    jsmn_init(&parser);
    int count = jsmn_parse(&parser, json, length, tokens, JS_RESOLVE_TOKENS);
    if (count < 1)
        return 0;

    int array = object_field(json, tokens, count, 0, array_key);
    if (array < 0 || tokens[array].type != JSMN_ARRAY)
        return 0;

    int found = 0;
    int next = array + 1;
    for (int i = 0; i < tokens[array].size && found < max; i++) {
        if (next >= count)
            break;
        int object = next;
        if (tokens[object].type == JSMN_OBJECT) {
            candidate current;
            memset(&current, 0, sizeof current);
            char name[256] = "";
            char id[64] = "";
            char year_text[32] = "";
            token_string(json, tokens,
                         object_field(json, tokens, count, object, name_key),
                         name, sizeof name);
            token_string(json, tokens,
                         object_field(json, tokens, count, object, "id"),
                         id, sizeof id);
            if (year_key) {
                token_string(json, tokens,
                             object_field(json, tokens, count, object, year_key),
                             year_text, sizeof year_text);
                current.year = release_year(year_text);
            }
            if (name[0] != '\0') {
                snprintf(current.name, sizeof current.name, "%s", name);
                if (is_imdb_id(id))
                    snprintf(current.imdb, sizeof current.imdb, "%s", id);
                else
                    current.tmdb = strtol(id, NULL, 10);
                list[found++] = current;
            }
        }
        next = token_skip(tokens, count, object);
    }
    return found;
}

/* ------------------------------------------------------------------ */
/* Lookups                                                             */
/* ------------------------------------------------------------------ */

static int resolve_cinemeta(js_media *media, const char *query,
                            const js_resolve_config *config)
{
    const char *base = base_url("JUMPSKIP_CINEMETA_BASE", "https://v3-cinemeta.strem.io");
    char *encoded = url_encode(query);
    if (!encoded)
        return -1;
    char *url = js_asprintf("%s/catalog/%s/top/search=%s.json", base,
                            media->is_tv ? "series" : "movie", encoded);
    free(encoded);
    if (!url)
        return -1;

    js_log(JS_LOG_DEBUG, "cinemeta: %s", url);
    js_http_body body;
    memset(&body, 0, sizeof body);
    long status = 0;
    char error[128] = "";
    int rc = js_http_request("GET", url, NULL, NULL,
                             config->timeout_sec > 0 ? config->timeout_sec : JS_RESOLVE_TIMEOUT,
                             &body, &status, error, sizeof error);
    free(url);
    if (rc != 0 || status < 200 || status >= 300) {
        js_log(JS_LOG_DEBUG, "cinemeta failed: %s (%ld)", rc != 0 ? error : "http", status);
        js_http_body_free(&body);
        return -1;
    }

    candidate list[32];
    int count = gather_candidates(body.data ? body.data : "", body.length, "metas",
                                  "name", "releaseInfo", list, 32);
    candidate best;
    memset(&best, 0, sizeof best);
    int best_score = -1000;
    for (int i = 0; i < count; i++)
        consider(&best, &best_score, &list[i], query, media->year, media->is_tv);
    js_http_body_free(&body);

    if (best.imdb[0] == '\0' || best_score < JS_SCORE_THRESHOLD)
        return -1;

    media->imdb = js_strdup(best.imdb);
    if (!media->imdb)
        return -1;
    js_log(JS_LOG_INFO, "Resolved '%s' to %s via Cinemeta (score=%d)", query, best.imdb, best_score);
    return 0;
}

static int fetch_external_ids(js_media *media, const js_resolve_config *config,
                              long tmdb_id, char *imdb_out, size_t imdb_size,
                              long *tvdb_out)
{
    const char *base = base_url("JUMPSKIP_TMDB_BASE", "https://api.themoviedb.org/3");
    char *encoded_key = url_encode(config->tmdb_key ? config->tmdb_key : "");
    if (!encoded_key)
        return -1;
    char *url = js_asprintf("%s/%s/%ld/external_ids?api_key=%s", base,
                            media->is_tv ? "tv" : "movie", tmdb_id, encoded_key);
    free(encoded_key);
    if (!url)
        return -1;

    js_http_body body;
    memset(&body, 0, sizeof body);
    long status = 0;
    char error[128] = "";
    int rc = js_http_request("GET", url, NULL, NULL,
                             config->timeout_sec > 0 ? config->timeout_sec : JS_RESOLVE_TIMEOUT,
                             &body, &status, error, sizeof error);
    free(url);
    if (rc != 0 || status < 200 || status >= 300) {
        js_http_body_free(&body);
        return -1;
    }

    jsmn_parser parser;
    jsmntok_t tokens[JS_RESOLVE_TOKENS];
    jsmn_init(&parser);
    int count = jsmn_parse(&parser, body.data ? body.data : "", body.length,
                           tokens, JS_RESOLVE_TOKENS);
    int result = -1;
    if (count > 0 && tokens[0].type == JSMN_OBJECT) {
        char imdb[32] = "";
        token_string(body.data, tokens,
                     object_field(body.data, tokens, count, 0, "imdb_id"),
                     imdb, sizeof imdb);
        long tvdb = token_long(body.data, tokens,
                               object_field(body.data, tokens, count, 0, "tvdb_id"));
        if (is_imdb_id(imdb)) {
            snprintf(imdb_out, imdb_size, "%s", imdb);
            result = 0;
        }
        if (tvdb > 0 && tvdb_out)
            *tvdb_out = tvdb;
    }
    js_http_body_free(&body);
    return result;
}

static int resolve_tmdb(js_media *media, const char *query,
                        const js_resolve_config *config)
{
    if (!config->tmdb_key || !*config->tmdb_key)
        return -1;
    const char *base = base_url("JUMPSKIP_TMDB_BASE", "https://api.themoviedb.org/3");
    char *encoded_key = url_encode(config->tmdb_key);
    char *encoded_query = url_encode(query);
    if (!encoded_key || !encoded_query) {
        free(encoded_key);
        free(encoded_query);
        return -1;
    }
    char *url = js_asprintf("%s/search/%s?api_key=%s&query=%s", base,
                            media->is_tv ? "tv" : "movie", encoded_key, encoded_query);
    free(encoded_key);
    free(encoded_query);
    if (!url)
        return -1;
    if (media->year > 0) {
        char *extended = js_asprintf("%s&%s=%d", url,
                                     media->is_tv ? "first_air_date_year"
                                                  : "primary_release_year",
                                     media->year);
        free(url);
        url = extended;
        if (!url)
            return -1;
    }

    js_http_body body;
    memset(&body, 0, sizeof body);
    long status = 0;
    char error[128] = "";
    int rc = js_http_request("GET", url, NULL, NULL,
                             config->timeout_sec > 0 ? config->timeout_sec : JS_RESOLVE_TIMEOUT,
                             &body, &status, error, sizeof error);
    free(url);
    if (rc != 0 || status < 200 || status >= 300) {
        js_http_body_free(&body);
        return -1;
    }

    candidate list[32];
    int count = gather_candidates(body.data ? body.data : "", body.length, "results",
                                  media->is_tv ? "name" : "title",
                                  media->is_tv ? "first_air_date" : "release_date",
                                  list, 32);
    candidate best;
    memset(&best, 0, sizeof best);
    int best_score = -1000;
    for (int i = 0; i < count; i++)
        consider(&best, &best_score, &list[i], query, media->year, media->is_tv);
    js_http_body_free(&body);

    if (best.tmdb <= 0 || best_score < JS_SCORE_THRESHOLD)
        return -1;

    char imdb[32] = "";
    long tvdb = 0;
    if (fetch_external_ids(media, config, best.tmdb, imdb, sizeof imdb, &tvdb) != 0)
        return -1;

    media->imdb = js_strdup(imdb);
    if (!media->imdb)
        return -1;
    if (media->tmdb <= 0)
        media->tmdb = best.tmdb;
    if (media->tvdb <= 0 && tvdb > 0)
        media->tvdb = tvdb;
    js_log(JS_LOG_INFO, "Resolved '%s' to %s via TMDb (score=%d)", query, imdb, best_score);
    return 0;
}

void js_resolve_config_init(js_resolve_config *config)
{
    if (!config)
        return;
    memset(config, 0, sizeof(*config));
    config->timeout_sec = JS_RESOLVE_TIMEOUT;
}

int js_resolve_media(js_media *media, const js_resolve_config *config)
{
    if (!media)
        return -1;
    if (is_imdb_id(media->imdb))
        return 0;
    if (js_http_init() != 0)
        return -1;

    js_resolve_config defaults;
    if (!config) {
        js_resolve_config_init(&defaults);
        config = &defaults;
    }

    if (media->tmdb > 0 && config->tmdb_key && *config->tmdb_key) {
        char imdb[32] = "";
        long tvdb = 0;
        if (fetch_external_ids(media, config, media->tmdb, imdb, sizeof imdb, &tvdb) == 0) {
            media->imdb = js_strdup(imdb);
            if (media->tvdb <= 0 && tvdb > 0)
                media->tvdb = tvdb;
            if (media->imdb)
                return 0;
        }
    }

    char *query = js_title_clean(media->title);
    if (!query || query[0] == '\0') {
        free(query);
        return -1;
    }
    int result = resolve_cinemeta(media, query, config);
    if (result != 0)
        result = resolve_tmdb(media, query, config);
    free(query);
    return result;
}
