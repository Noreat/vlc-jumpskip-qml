#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "jumpskip/cache.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "jsmn.h"
#include "jumpskip/segment.h"
#include "jumpskip/util.h"

#define JS_CACHE_SCHEMA "vlc-jumpskip/1"
#define JS_CACHE_NAME_LEN 23 /* "e-" + 16 hex digits + ".json" */
#define JS_CACHE_MAX_FILE (4u * 1024u * 1024u)
#define JS_CACHE_MAX_TOKENS (1u << 20)

struct js_cache {
    char *dir;
};

/* ------------------------------------------------------------------------- */
/* Small dynamic string buffer                                               */
/* ------------------------------------------------------------------------- */

typedef struct {
    char  *data;
    size_t len;
    size_t cap;
    bool   failed;
} js_sbuf;

static void sb_init(js_sbuf *sb)
{
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
    sb->failed = false;
}

static bool sb_reserve(js_sbuf *sb, size_t extra)
{
    if (sb->failed)
        return false;
    if (extra > SIZE_MAX - sb->len - 1) {
        sb->failed = true;
        return false;
    }
    size_t need = sb->len + extra + 1;
    if (need <= sb->cap)
        return true;
    size_t cap = sb->cap ? sb->cap : 256;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) {
            cap = need;
            break;
        }
        cap *= 2;
    }
    char *grown = realloc(sb->data, cap);
    if (!grown) {
        sb->failed = true;
        return false;
    }
    sb->data = grown;
    sb->cap = cap;
    return true;
}

static void sb_add(js_sbuf *sb, const char *text, size_t length)
{
    if (!sb_reserve(sb, length))
        return;
    memcpy(sb->data + sb->len, text, length);
    sb->len += length;
    sb->data[sb->len] = '\0';
}

static void sb_adds(js_sbuf *sb, const char *text)
{
    sb_add(sb, text, strlen(text));
}

static void sb_putc(js_sbuf *sb, char c)
{
    sb_add(sb, &c, 1);
}

static void sb_addf(js_sbuf *sb, const char *fmt, ...)
{
    char stack[64];
    va_list ap;
    va_start(ap, fmt);
    int needed = vsnprintf(stack, sizeof(stack), fmt, ap);
    va_end(ap);
    if (needed < 0) {
        sb->failed = true;
        return;
    }
    if ((size_t)needed < sizeof(stack)) {
        sb_add(sb, stack, (size_t)needed);
        return;
    }
    char *heap = malloc((size_t)needed + 1);
    if (!heap) {
        sb->failed = true;
        return;
    }
    va_start(ap, fmt);
    vsnprintf(heap, (size_t)needed + 1, fmt, ap);
    va_end(ap);
    sb_add(sb, heap, (size_t)needed);
    free(heap);
}

/* JSON string escaping: ", \, and control characters (as \u00XX). */
static void sb_add_json_string(js_sbuf *sb, const char *text)
{
    sb_putc(sb, '"');
    if (text) {
        for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
            switch (*p) {
            case '"':
                sb_adds(sb, "\\\"");
                break;
            case '\\':
                sb_adds(sb, "\\\\");
                break;
            case '\b':
                sb_adds(sb, "\\b");
                break;
            case '\f':
                sb_adds(sb, "\\f");
                break;
            case '\n':
                sb_adds(sb, "\\n");
                break;
            case '\r':
                sb_adds(sb, "\\r");
                break;
            case '\t':
                sb_adds(sb, "\\t");
                break;
            default:
                if (*p < 0x20)
                    sb_addf(sb, "\\u%04x", (unsigned)*p);
                else
                    sb_putc(sb, (char)*p);
                break;
            }
        }
    }
    sb_putc(sb, '"');
}

/* ------------------------------------------------------------------------- */
/* jsmn helpers                                                              */
/* ------------------------------------------------------------------------- */

/* Returns the index just past the subtree rooted at i, or -1. */
static int tok_skip(const jsmntok_t *toks, int ntokens, int i)
{
    if (!toks || i < 0 || i >= ntokens)
        return -1;
    int pending = toks[i].size; /* children still to consume */
    int j = i + 1;
    while (pending > 0) {
        if (j >= ntokens)
            return -1;
        pending += toks[j].size;
        pending--;
        j++;
    }
    return j;
}

static int tok_len(const jsmntok_t *tok)
{
    if (!tok || tok->start < 0 || tok->end < tok->start)
        return 0;
    return tok->end - tok->start;
}

static bool tok_eq(const char *json, const jsmntok_t *tok, const char *text)
{
    if (!json || !tok || !text || tok->type != JSMN_STRING)
        return false;
    size_t length = strlen(text);
    if ((size_t)tok_len(tok) != length)
        return false;
    return memcmp(json + tok->start, text, length) == 0;
}

static bool tok_eq_literal(const char *json, const jsmntok_t *tok, const char *text)
{
    if (!json || !tok || !text || tok->type != JSMN_PRIMITIVE)
        return false;
    size_t length = strlen(text);
    if ((size_t)tok_len(tok) != length)
        return false;
    return memcmp(json + tok->start, text, length) == 0;
}

static bool tok_is_null(const char *json, const jsmntok_t *tok)
{
    return tok_eq_literal(json, tok, "null");
}

static int hex_value(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static bool utf8_append(char *dst, size_t *len, unsigned cp)
{
    if (cp == 0 || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
        return false;
    if (cp < 0x80u) {
        dst[(*len)++] = (char)cp;
    } else if (cp < 0x800u) {
        dst[(*len)++] = (char)(0xC0u | (cp >> 6));
        dst[(*len)++] = (char)(0x80u | (cp & 0x3Fu));
    } else if (cp < 0x10000u) {
        dst[(*len)++] = (char)(0xE0u | (cp >> 12));
        dst[(*len)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        dst[(*len)++] = (char)(0x80u | (cp & 0x3Fu));
    } else {
        dst[(*len)++] = (char)(0xF0u | (cp >> 18));
        dst[(*len)++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        dst[(*len)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        dst[(*len)++] = (char)(0x80u | (cp & 0x3Fu));
    }
    return true;
}

/* Reads exactly four hex digits at json[pos], returns codepoint or -1. */
static long read_hex4(const char *json, size_t pos, size_t end)
{
    if (pos + 4 > end)
        return -1;
    long value = 0;
    for (size_t i = 0; i < 4; i++) {
        int digit = hex_value((unsigned char)json[pos + i]);
        if (digit < 0)
            return -1;
        value = value * 16 + digit;
    }
    return value;
}

/*
 * Returns an unescaped, NUL-terminated copy of a JSMN_STRING token.
 * Unescaped control characters, invalid escapes and embedded NULs are
 * rejected (NULL) because the on-disk format is written by us and must stay
 * valid JSON.
 */
static char *tok_unescape(const char *json, const jsmntok_t *tok)
{
    if (!json || !tok || tok->type != JSMN_STRING || tok->start < 0 || tok->end < tok->start)
        return NULL;
    size_t length = (size_t)tok_len(tok);
    char *out = malloc(length * 3 + 1);
    if (!out)
        return NULL;
    size_t used = 0;
    size_t i = (size_t)tok->start;
    size_t end = (size_t)tok->end;
    while (i < end) {
        unsigned char c = (unsigned char)json[i++];
        if (c < 0x20)
            goto fail; /* unescaped control character */
        if (c != '\\') {
            out[used++] = (char)c;
            continue;
        }
        if (i >= end)
            goto fail;
        unsigned char esc = (unsigned char)json[i++];
        switch (esc) {
        case '"':
        case '\\':
        case '/':
            out[used++] = (char)esc;
            break;
        case 'b':
            out[used++] = '\b';
            break;
        case 'f':
            out[used++] = '\f';
            break;
        case 'n':
            out[used++] = '\n';
            break;
        case 'r':
            out[used++] = '\r';
            break;
        case 't':
            out[used++] = '\t';
            break;
        case 'u': {
            long cp = read_hex4(json, i, end);
            if (cp < 0)
                goto fail;
            i += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                /* expect a low surrogate */
                if (i + 1 >= end || json[i] != '\\' || json[i + 1] != 'u')
                    goto fail;
                i += 2;
                long low = read_hex4(json, i, end);
                if (low < 0xDC00 || low > 0xDFFF)
                    goto fail;
                i += 4;
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                goto fail;
            }
            if (!utf8_append(out, &used, (unsigned)cp))
                goto fail;
            break;
        }
        default:
            goto fail;
        }
    }
    out[used] = '\0';
    return out;
fail:
    free(out);
    return NULL;
}

static int tok_int64(const char *json, const jsmntok_t *tok, int64_t *out)
{
    if (!json || !tok || !out || tok->type != JSMN_PRIMITIVE)
        return -1;
    int length = tok_len(tok);
    if (length <= 0 || length > 20)
        return -1;
    char buf[24];
    memcpy(buf, json + tok->start, (size_t)length);
    buf[length] = '\0';
    const char *p = buf;
    if (*p == '-')
        p++;
    if (*p < '0' || *p > '9')
        return -1;
    for (; *p; p++) {
        if (*p < '0' || *p > '9')
            return -1;
    }
    errno = 0;
    char *end = NULL;
    long long value = strtoll(buf, &end, 10);
    if (errno != 0 || !end || *end != '\0')
        return -1;
    *out = (int64_t)value;
    return 0;
}

static int tok_double(const char *json, const jsmntok_t *tok, double *out)
{
    if (!json || !tok || !out || tok->type != JSMN_PRIMITIVE)
        return -1;
    int length = tok_len(tok);
    if (length <= 0 || length > 63)
        return -1;
    char buf[64];
    memcpy(buf, json + tok->start, (size_t)length);
    buf[length] = '\0';
    /* JSON numbers: optional '-', digits, optional fraction/exponent. */
    const char *p = buf;
    if (*p == '-')
        p++;
    if (*p < '0' || *p > '9')
        return -1;
    for (; *p; p++) {
        char c = *p;
        if ((c < '0' || c > '9') && c != '.' && c != 'e' && c != 'E' && c != '+' &&
            c != '-')
            return -1;
    }
    errno = 0;
    char *end = NULL;
    double value = strtod(buf, &end);
    if (errno != 0 || !end || *end != '\0')
        return -1;
    if (!isfinite(value))
        return -1;
    *out = value;
    return 0;
}

static int tok_bool(const char *json, const jsmntok_t *tok, bool *out)
{
    if (tok_eq_literal(json, tok, "true")) {
        *out = true;
        return 0;
    }
    if (tok_eq_literal(json, tok, "false")) {
        *out = false;
        return 0;
    }
    return -1;
}

static int tok_to_int(const char *json, const jsmntok_t *tok, int *out)
{
    int64_t value = 0;
    if (tok_int64(json, tok, &value) != 0)
        return -1;
    if (value < INT_MIN || value > INT_MAX)
        return -1;
    *out = (int)value;
    return 0;
}

static int tok_to_long(const char *json, const jsmntok_t *tok, long *out)
{
    int64_t value = 0;
    if (tok_int64(json, tok, &value) != 0)
        return -1;
    if (value < LONG_MIN || value > LONG_MAX)
        return -1;
    *out = (long)value;
    return 0;
}

/* Parses the JSON text into a freshly allocated token array. */
static int parse_tokens(const char *json, size_t length, jsmntok_t **out)
{
    if (!json || !out || length == 0)
        return -1;
    size_t count = 256;
    for (;;) {
        jsmntok_t *toks = malloc(count * sizeof(*toks));
        if (!toks)
            return -1;
        jsmn_parser parser;
        jsmn_init(&parser);
        int result = jsmn_parse(&parser, json, length, toks, (unsigned)count);
        if (result == JSMN_ERROR_NOMEM) {
            free(toks);
            if (count >= JS_CACHE_MAX_TOKENS)
                return -1;
            count *= 2;
            continue;
        }
        if (result < 0) {
            free(toks);
            return -1;
        }
        *out = toks;
        return result;
    }
}

/* ------------------------------------------------------------------------- */
/* Media / segment parsing                                                   */
/* ------------------------------------------------------------------------- */

static int parse_media_object(const char *json, const jsmntok_t *toks, int ntokens,
                              int index, js_media *media)
{
    if (!toks || index < 0 || index >= ntokens || toks[index].type != JSMN_OBJECT)
        return -1;
    int pairs = toks[index].size;
    int j = index + 1;
    for (int p = 0; p < pairs; p++) {
        if (j >= ntokens || toks[j].type != JSMN_STRING)
            return -1;
        const jsmntok_t *key = &toks[j];
        int value = j + 1;
        if (value >= ntokens)
            return -1;
        int next = tok_skip(toks, ntokens, value);
        if (next < 0)
            return -1;
        const jsmntok_t *val = &toks[value];

        if (tok_eq(json, key, "title")) {
            if (tok_is_null(json, val)) {
                free(media->title);
                media->title = NULL;
            } else {
                char *text = tok_unescape(json, val);
                if (!text)
                    return -1;
                free(media->title);
                media->title = text;
            }
        } else if (tok_eq(json, key, "year")) {
            if (tok_to_int(json, val, &media->year) != 0)
                return -1;
        } else if (tok_eq(json, key, "season")) {
            if (tok_to_int(json, val, &media->season) != 0)
                return -1;
        } else if (tok_eq(json, key, "episode")) {
            if (tok_to_int(json, val, &media->episode) != 0)
                return -1;
        } else if (tok_eq(json, key, "imdb")) {
            if (tok_is_null(json, val)) {
                free(media->imdb);
                media->imdb = NULL;
            } else {
                char *text = tok_unescape(json, val);
                if (!text)
                    return -1;
                free(media->imdb);
                media->imdb = text;
            }
        } else if (tok_eq(json, key, "tmdb")) {
            if (tok_to_long(json, val, &media->tmdb) != 0)
                return -1;
        } else if (tok_eq(json, key, "tvdb")) {
            if (tok_to_long(json, val, &media->tvdb) != 0)
                return -1;
        } else if (tok_eq(json, key, "mal")) {
            if (tok_to_long(json, val, &media->mal) != 0)
                return -1;
        } else if (tok_eq(json, key, "is_tv")) {
            if (tok_bool(json, val, &media->is_tv) != 0)
                return -1;
        } else if (tok_eq(json, key, "duration")) {
            if (tok_double(json, val, &media->duration) != 0)
                return -1;
        }
        /* unknown fields are ignored */
        j = next;
    }
    return 0;
}

static int parse_segment_object(const char *json, const jsmntok_t *toks, int ntokens,
                                int index, js_segment *segment)
{
    if (!toks || index < 0 || index >= ntokens || toks[index].type != JSMN_OBJECT)
        return -1;
    memset(segment, 0, sizeof(*segment));
    segment->kind = JS_SEG_INTRO;
    segment->provider[0] = '\0';
    bool have_kind = false;
    int pairs = toks[index].size;
    int j = index + 1;
    for (int p = 0; p < pairs; p++) {
        if (j >= ntokens || toks[j].type != JSMN_STRING)
            return -1;
        const jsmntok_t *key = &toks[j];
        int value = j + 1;
        if (value >= ntokens)
            return -1;
        int next = tok_skip(toks, ntokens, value);
        if (next < 0)
            return -1;
        const jsmntok_t *val = &toks[value];

        if (tok_eq(json, key, "kind")) {
            char *name = tok_unescape(json, val);
            if (!name)
                return -1;
            bool ok = js_segment_kind_parse(name, &segment->kind);
            free(name);
            if (!ok)
                return -1;
            have_kind = true;
        } else if (tok_eq(json, key, "start")) {
            if (tok_double(json, val, &segment->start) != 0)
                return -1;
        } else if (tok_eq(json, key, "end")) {
            if (tok_double(json, val, &segment->end) != 0)
                return -1;
        } else if (tok_eq(json, key, "provider")) {
            char *text = tok_unescape(json, val);
            if (!text)
                return -1;
            snprintf(segment->provider, sizeof(segment->provider), "%s", text);
            free(text);
        }
        j = next;
    }
    return have_kind ? 0 : -1;
}

static int parse_segments_array(const char *json, const jsmntok_t *toks, int ntokens,
                                int index, js_segment **out, size_t *out_count)
{
    if (!toks || index < 0 || index >= ntokens || toks[index].type != JSMN_ARRAY)
        return -1;
    int count = toks[index].size;
    if (count < 0)
        return -1;
    js_segment *segments = NULL;
    if (count > 0) {
        segments = calloc((size_t)count, sizeof(*segments));
        if (!segments)
            return -1;
    }
    int j = index + 1;
    for (int s = 0; s < count; s++) {
        if (j >= ntokens || toks[j].type != JSMN_OBJECT) {
            free(segments);
            return -1;
        }
        int next = tok_skip(toks, ntokens, j);
        if (next < 0) {
            free(segments);
            return -1;
        }
        if (parse_segment_object(json, toks, ntokens, j, &segments[s]) != 0) {
            free(segments);
            return -1;
        }
        j = next;
    }
    *out = segments;
    *out_count = (size_t)count;
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Entry lifecycle                                                           */
/* ------------------------------------------------------------------------- */

void js_entry_init(js_entry *entry)
{
    if (!entry)
        return;
    memset(entry, 0, sizeof(*entry));
}

void js_entry_free(js_entry *entry)
{
    if (!entry)
        return;
    free(entry->key);
    js_media_free(&entry->media);
    free(entry->segments);
    memset(entry, 0, sizeof(*entry));
}

/* ------------------------------------------------------------------------- */
/* Serialization                                                             */
/* ------------------------------------------------------------------------- */

char *js_entry_to_json(const js_entry *entry)
{
    if (!entry)
        return NULL;
    js_sbuf sb;
    sb_init(&sb);

    sb_adds(&sb, "{\"schema\":");
    sb_add_json_string(&sb, JS_CACHE_SCHEMA);
    sb_adds(&sb, ",\"key\":");
    sb_add_json_string(&sb, entry->key ? entry->key : "");

    sb_adds(&sb, ",\"media\":{\"title\":");
    if (entry->media.title)
        sb_add_json_string(&sb, entry->media.title);
    else
        sb_adds(&sb, "null");
    sb_addf(&sb, ",\"year\":%d", entry->media.year);
    sb_addf(&sb, ",\"season\":%d", entry->media.season);
    sb_addf(&sb, ",\"episode\":%d", entry->media.episode);
    sb_adds(&sb, ",\"imdb\":");
    if (entry->media.imdb)
        sb_add_json_string(&sb, entry->media.imdb);
    else
        sb_adds(&sb, "null");
    sb_addf(&sb, ",\"tmdb\":%ld", entry->media.tmdb);
    sb_addf(&sb, ",\"tvdb\":%ld", entry->media.tvdb);
    sb_addf(&sb, ",\"mal\":%ld", entry->media.mal);
    sb_adds(&sb, ",\"is_tv\":");
    sb_adds(&sb, entry->media.is_tv ? "true" : "false");
    sb_addf(&sb, ",\"duration\":%.3f}", entry->media.duration);

    sb_addf(&sb, ",\"fetched_at\":%lld", (long long)entry->fetched_at);
    sb_addf(&sb, ",\"expires_at\":%lld", (long long)entry->expires_at);
    sb_adds(&sb, ",\"segments\":[");
    for (size_t i = 0; entry->segments && i < entry->segment_count; i++) {
        const js_segment *segment = &entry->segments[i];
        const char *kind = js_segment_kind_name(segment->kind);
        if (!kind)
            kind = "intro";
        if (i > 0)
            sb_putc(&sb, ',');
        sb_adds(&sb, "{\"kind\":");
        sb_add_json_string(&sb, kind);
        sb_addf(&sb, ",\"start\":%.3f", segment->start);
        sb_addf(&sb, ",\"end\":%.3f", segment->end);
        sb_adds(&sb, ",\"provider\":");
        /* provider is a fixed-size array; force termination before escaping */
        char provider[sizeof(segment->provider) + 1];
        memcpy(provider, segment->provider, sizeof(segment->provider));
        provider[sizeof(segment->provider)] = '\0';
        sb_add_json_string(&sb, provider);
        sb_putc(&sb, '}');
    }
    sb_adds(&sb, "]}");

    if (sb.failed) {
        free(sb.data);
        return NULL;
    }
    if (!sb.data)
        return js_strdup("{}");
    return sb.data;
}

int js_entry_from_json(const char *json, size_t length, js_entry *out)
{
    if (!json || !out || length == 0)
        return -1;
    /* jsmn stops silently at NUL; embedded NULs are never valid here. */
    if (memchr(json, '\0', length) != NULL)
        return -1;

    jsmntok_t *toks = NULL;
    int ntokens = parse_tokens(json, length, &toks);
    if (ntokens <= 0 || !toks) {
        free(toks);
        return -1;
    }
    if (toks[0].type != JSMN_OBJECT || tok_skip(toks, ntokens, 0) != ntokens) {
        free(toks);
        return -1;
    }
    if (toks[0].size <= 0) {
        free(toks);
        return -1;
    }

    js_entry tmp;
    js_entry_init(&tmp);
    bool have_schema = false;
    bool have_key = false;
    bool have_media = false;
    bool have_segments = false;
    int pairs = toks[0].size;
    int j = 1;
    for (int p = 0; p < pairs; p++) {
        if (j >= ntokens || toks[j].type != JSMN_STRING)
            goto fail;
        const jsmntok_t *key = &toks[j];
        int value = j + 1;
        if (value >= ntokens)
            goto fail;
        int next = tok_skip(toks, ntokens, value);
        if (next < 0)
            goto fail;
        const jsmntok_t *val = &toks[value];

        if (tok_eq(json, key, "schema")) {
            if (!tok_eq(json, val, JS_CACHE_SCHEMA))
                goto fail;
            have_schema = true;
        } else if (tok_eq(json, key, "key")) {
            char *text = tok_unescape(json, val);
            if (!text)
                goto fail;
            free(tmp.key);
            tmp.key = text;
            have_key = true;
        } else if (tok_eq(json, key, "media")) {
            js_media_free(&tmp.media);
            js_media_init(&tmp.media);
            if (parse_media_object(json, toks, ntokens, value, &tmp.media) != 0)
                goto fail;
            have_media = true;
        } else if (tok_eq(json, key, "fetched_at")) {
            if (tok_int64(json, val, &tmp.fetched_at) != 0)
                goto fail;
        } else if (tok_eq(json, key, "expires_at")) {
            if (tok_int64(json, val, &tmp.expires_at) != 0)
                goto fail;
        } else if (tok_eq(json, key, "segments")) {
            js_segment *segments = NULL;
            size_t count = 0;
            if (parse_segments_array(json, toks, ntokens, value, &segments, &count) != 0)
                goto fail;
            free(tmp.segments);
            tmp.segments = segments;
            tmp.segment_count = count;
            have_segments = true;
        }
        j = next;
    }

    if (!have_schema || !have_key || !have_media || !have_segments)
        goto fail;

    free(toks);
    *out = tmp;
    return 0;

fail:
    js_entry_free(&tmp);
    free(toks);
    return -1;
}

/* ------------------------------------------------------------------------- */
/* Cache directory                                                           */
/* ------------------------------------------------------------------------- */

static bool entry_name_valid(const char *name)
{
    if (!name || strlen(name) != JS_CACHE_NAME_LEN)
        return false;
    if (name[0] != 'e' || name[1] != '-')
        return false;
    for (int i = 2; i < 18; i++) {
        char c = name[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return strcmp(name + 18, ".json") == 0;
}

static char *entry_path(const js_cache *cache, const char *key)
{
    if (!cache || !cache->dir || !key)
        return NULL;
    uint64_t hash = js_hash_fnv1a(key, strlen(key));
    char name[JS_CACHE_NAME_LEN + 1];
    snprintf(name, sizeof(name), "e-%016llx.json", (unsigned long long)hash);
    return js_path_join(cache->dir, name);
}

js_cache *js_cache_open(const char *dir)
{
    if (!dir || !*dir)
        return NULL;
    js_cache *cache = calloc(1, sizeof(*cache));
    if (!cache)
        return NULL;
    cache->dir = js_strdup(dir);
    if (!cache->dir) {
        free(cache);
        return NULL;
    }
    if (js_mkdir_p(cache->dir) != 0) {
        js_log(JS_LOG_ERROR, "cache: cannot create directory '%s': %s", cache->dir,
               strerror(errno));
        free(cache->dir);
        free(cache);
        return NULL;
    }
    return cache;
}

void js_cache_close(js_cache *cache)
{
    if (!cache)
        return;
    free(cache->dir);
    free(cache);
}

const char *js_cache_dir(const js_cache *cache)
{
    return cache ? cache->dir : NULL;
}

/* ------------------------------------------------------------------------- */
/* File helpers                                                              */
/* ------------------------------------------------------------------------- */

static char *read_whole_file(const char *path, size_t *out_length)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return NULL;
    size_t cap = 512;
    size_t len = 0;
    char *data = malloc(cap);
    if (!data) {
        fclose(file);
        return NULL;
    }
    for (;;) {
        if (len == cap) {
            if (cap >= JS_CACHE_MAX_FILE) {
                js_log(JS_LOG_WARN, "cache: file '%s' is too large", path);
                free(data);
                fclose(file);
                return NULL;
            }
            size_t next_cap = cap * 2;
            char *grown = realloc(data, next_cap);
            if (!grown) {
                free(data);
                fclose(file);
                return NULL;
            }
            data = grown;
            cap = next_cap;
        }
        size_t got = fread(data + len, 1, cap - len, file);
        len += got;
        if (got == 0) {
            if (ferror(file)) {
                free(data);
                fclose(file);
                return NULL;
            }
            break; /* EOF */
        }
    }
    fclose(file);
    char *shrunk = realloc(data, len + 1);
    if (!shrunk) {
        free(data);
        return NULL;
    }
    shrunk[len] = '\0';
    *out_length = len;
    return shrunk;
}

static int write_all(int fd, const char *data, size_t length)
{
    size_t written = 0;
    while (written < length) {
        ssize_t rc = write(fd, data + written, length - written);
        if (rc < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (rc == 0)
            return -1;
        written += (size_t)rc;
    }
    return 0;
}

typedef struct {
    char  *name;
    time_t mtime;
} cache_file;

static int compare_mtime(const void *a, const void *b)
{
    const cache_file *fa = a;
    const cache_file *fb = b;
    if (fa->mtime < fb->mtime)
        return -1;
    if (fa->mtime > fb->mtime)
        return 1;
    return strcmp(fa->name, fb->name);
}

static void free_cache_files(cache_file *files, int count)
{
    if (!files)
        return;
    for (int i = 0; i < count; i++)
        free(files[i].name);
    free(files);
}

/*
 * Collects every entry file in the cache directory. Returns the number of
 * files, or -1 when the directory cannot be opened. The caller owns the array.
 */
static int scan_cache_files(const js_cache *cache, cache_file **out)
{
    *out = NULL;
    if (!cache || !cache->dir)
        return -1;
    DIR *dir = opendir(cache->dir);
    if (!dir) {
        js_log(JS_LOG_ERROR, "cache: cannot open directory '%s': %s", cache->dir,
               strerror(errno));
        return -1;
    }
    int count = 0;
    int cap = 0;
    cache_file *files = NULL;
    struct dirent *de = NULL;
    while ((de = readdir(dir)) != NULL) {
        if (!entry_name_valid(de->d_name))
            continue;
        char *path = js_path_join(cache->dir, de->d_name);
        if (!path)
            continue;
        struct stat st;
        int stat_rc = stat(path, &st);
        free(path);
        if (stat_rc != 0 || !S_ISREG(st.st_mode))
            continue;
        if (count == cap) {
            int next_cap = cap ? cap * 2 : 16;
            cache_file *grown = realloc(files, (size_t)next_cap * sizeof(*files));
            if (!grown) {
                free_cache_files(files, count);
                closedir(dir);
                return -1;
            }
            files = grown;
            cap = next_cap;
        }
        files[count].name = js_strdup(de->d_name);
        if (!files[count].name) {
            free_cache_files(files, count);
            closedir(dir);
            return -1;
        }
        files[count].mtime = st.st_mtime;
        count++;
    }
    closedir(dir);
    *out = files;
    return count;
}

/* ------------------------------------------------------------------------- */
/* Cache operations                                                          */
/* ------------------------------------------------------------------------- */

int js_cache_lookup(js_cache *cache, const js_media *media, int64_t now, js_entry *out)
{
    if (!cache || !media || !out)
        return 0;
    char *key = js_media_key(media);
    if (!key || !*key) {
        free(key);
        return 0;
    }
    char *path = entry_path(cache, key);
    if (!path) {
        free(key);
        return 0;
    }
    size_t length = 0;
    char *data = read_whole_file(path, &length);
    free(path);
    if (!data) {
        free(key);
        return 0;
    }
    js_entry tmp;
    js_entry_init(&tmp);
    int rc = js_entry_from_json(data, length, &tmp);
    free(data);
    if (rc != 0) {
        js_log(JS_LOG_DEBUG, "cache: ignoring unparsable entry for '%s'", key);
        free(key);
        return 0;
    }
    if (!tmp.key || strcmp(tmp.key, key) != 0) {
        js_log(JS_LOG_DEBUG, "cache: key mismatch for '%s'", key);
        js_entry_free(&tmp);
        free(key);
        return 0;
    }
    free(key);
    int result = now < tmp.expires_at ? 1 : 2;
    *out = tmp;
    return result;
}

int js_cache_store(js_cache *cache, const js_entry *entry)
{
    if (!cache || !entry || !entry->key || !*entry->key) {
        js_log(JS_LOG_ERROR, "cache: refusing to store entry without key");
        return -1;
    }
    char *json = js_entry_to_json(entry);
    if (!json) {
        js_log(JS_LOG_ERROR, "cache: cannot serialize entry '%s'", entry->key);
        return -1;
    }
    char *path = entry_path(cache, entry->key);
    if (!path) {
        js_log(JS_LOG_ERROR, "cache: cannot build path for '%s'", entry->key);
        free(json);
        return -1;
    }
    char *tmp_path = js_asprintf("%s.tmp-%ld", path, (long)getpid());
    if (!tmp_path) {
        free(json);
        free(path);
        return -1;
    }
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        js_log(JS_LOG_ERROR, "cache: cannot open '%s': %s", tmp_path, strerror(errno));
        free(tmp_path);
        free(path);
        free(json);
        return -1;
    }
    int failed = 0;
    if (write_all(fd, json, strlen(json)) != 0) {
        js_log(JS_LOG_ERROR, "cache: write to '%s' failed: %s", tmp_path, strerror(errno));
        failed = 1;
    }
    if (!failed && fsync(fd) != 0) {
        js_log(JS_LOG_WARN, "cache: fsync '%s' failed: %s", tmp_path, strerror(errno));
        /* not fatal: the rename still gives atomic visibility */
    }
    if (close(fd) != 0 && !failed) {
        js_log(JS_LOG_ERROR, "cache: close '%s' failed: %s", tmp_path, strerror(errno));
        failed = 1;
    }
    if (!failed && rename(tmp_path, path) != 0) {
        js_log(JS_LOG_ERROR, "cache: rename '%s' -> '%s' failed: %s", tmp_path, path,
               strerror(errno));
        failed = 1;
    }
    if (failed)
        unlink(tmp_path);
    free(tmp_path);
    free(path);
    free(json);
    return failed ? -1 : 0;
}

int js_cache_prune(js_cache *cache, int max_entries, int max_age_days, int *removed)
{
    if (removed)
        *removed = 0;
    cache_file *files = NULL;
    int count = scan_cache_files(cache, &files);
    if (count < 0)
        return -1;

    int removed_count = 0;
    if (max_age_days > 0) {
        int64_t now = js_now_sec();
        int64_t limit = (int64_t)max_age_days * 86400;
        int kept = 0;
        for (int i = 0; i < count; i++) {
            if (now - (int64_t)files[i].mtime > limit) {
                char *path = js_path_join(cache->dir, files[i].name);
                if (path && unlink(path) == 0) {
                    removed_count++;
                    free(path);
                    free(files[i].name);
                    continue;
                }
                js_log(JS_LOG_WARN, "cache: cannot remove '%s'", files[i].name);
                free(path);
            }
            files[kept++] = files[i];
        }
        count = kept;
    }

    if (max_entries > 0 && count > max_entries) {
        qsort(files, (size_t)count, sizeof(*files), compare_mtime);
        int to_remove = count - max_entries;
        for (int i = 0; i < to_remove; i++) {
            char *path = js_path_join(cache->dir, files[i].name);
            if (path && unlink(path) == 0)
                removed_count++;
            else
                js_log(JS_LOG_WARN, "cache: cannot remove '%s'", files[i].name);
            free(path);
            free(files[i].name);
            files[i].name = NULL;
        }
    }

    free_cache_files(files, count);
    if (removed)
        *removed = removed_count;
    return 0;
}

int js_cache_count(js_cache *cache)
{
    cache_file *files = NULL;
    int count = scan_cache_files(cache, &files);
    if (count < 0)
        return -1;
    free_cache_files(files, count);
    return count;
}

int js_cache_clear(js_cache *cache)
{
    cache_file *files = NULL;
    int count = scan_cache_files(cache, &files);
    if (count < 0)
        return -1;
    int removed = 0;
    for (int i = 0; i < count; i++) {
        char *path = js_path_join(cache->dir, files[i].name);
        if (path && unlink(path) == 0)
            removed++;
        else
            js_log(JS_LOG_WARN, "cache: cannot remove '%s'", files[i].name);
        free(path);
    }
    free_cache_files(files, count);
    return removed;
}
