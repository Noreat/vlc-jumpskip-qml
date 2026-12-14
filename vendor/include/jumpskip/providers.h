#ifndef JUMPSKIP_PROVIDERS_H
#define JUMPSKIP_PROVIDERS_H

#include <stdbool.h>
#include <stddef.h>

#include "jumpskip/media.h"
#include "jumpskip/segment.h"

typedef struct {
    char *theintrodb_key;
    char *introdb_key;
    char *skipdb_key;
    char *tmdb_key;
    char *priority_tv;     /* comma separated, e.g. "introdb,theintrodb,skipdb" */
    char *priority_movie;
    char *priority_anime;  /* e.g. "aniskip,introdb" */
    int   timeout_sec;     /* default 8 */
} js_provider_config;

typedef struct {
    char             name[16];
    bool             ok;
    js_segment      *segments;
    size_t           segment_count;
    char             error[160];
} js_provider_result;

typedef struct {
    char  **names;
    size_t  count;
} js_provider_list;

void js_provider_config_init(js_provider_config *config);
void js_provider_config_free(js_provider_config *config);

/* Providers configured for the media type, in priority order. */
int js_provider_list_for_media(const js_provider_config *config, const js_media *media,
                               js_provider_list *out);
void js_provider_list_free(js_provider_list *list);

/*
 * Queries one provider over HTTP and normalizes the response. The caller owns
 * out->segments. Returns 0 when the request and response were handled, -1 on
 * transport errors (out->error describes the cause). A provider that reports
 * "nothing found" is not an error: ok stays true and segment_count is 0.
 */
int js_providers_query(const js_media *media, const char *provider,
                       const js_provider_config *config, js_provider_result *out);

/*
 * Submission (reporting timestamps).
 * Providers without a configured API key cannot be used; the caller decides
 * which providers to ask and whether to send at all.
 */
typedef struct {
    bool ok;
    long http_status;
    char message[200];  /* human readable status or error */
} js_submit_result;

bool js_provider_supports_submission(const char *provider, js_segment_kind kind);

/*
 * Builds the JSON request body for one provider/segment. Returns 0 on success
 * and a malloc'd string in *json_out, -1 when the provider does not support the
 * segment type (or the media lacks required ids). No network access.
 */
int js_provider_submission_payload(const char *provider, const js_media *media,
                                   js_segment_kind kind, double start, double end,
                                   double duration, char **json_out);

/* Sends one submission. Returns 0 when the provider accepted it (2xx or 409),
 * -1 otherwise; out describes the result in both cases. */
int js_providers_submit(const js_media *media, js_segment_kind kind, double start,
                        double end, const js_provider_config *config,
                        const char *provider, js_submit_result *out);

/*
 * Pure response parser, exposed for tests. duration is used for segments whose
 * end is anchored to the end of the file (outros, previews).
 */
int js_provider_parse_response(const char *provider, const char *json, size_t length,
                               double duration, js_provider_result *out);

#endif
