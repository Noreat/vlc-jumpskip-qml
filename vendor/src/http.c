#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "jumpskip/http.h"

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JS_HTTP_BODY_LIMIT      ((size_t)4 * 1024u * 1024u)
#define JS_HTTP_CONNECT_TIMEOUT 4

void js_http_body_free(js_http_body *body)
{
    if (!body)
        return;
    free(body->data);
    memset(body, 0, sizeof(*body));
}

static size_t body_write(void *contents, size_t size, size_t nmemb, void *userdata)
{
    size_t chunk = size * nmemb;
    js_http_body *body = userdata;
    if (body->length + chunk + 1 > JS_HTTP_BODY_LIMIT) {
        body->too_large = true;
        return 0;
    }
    if (body->length + chunk + 1 > body->capacity) {
        size_t next = body->capacity ? body->capacity : 4096;
        while (next < body->length + chunk + 1)
            next *= 2;
        char *grown = realloc(body->data, next);
        if (!grown)
            return 0;
        body->data = grown;
        body->capacity = next;
    }
    memcpy(body->data + body->length, contents, chunk);
    body->length += chunk;
    body->data[body->length] = '\0';
    return chunk;
}

int js_http_init(void)
{
    static bool initialized;
    static bool failed;
    if (initialized)
        return 0;
    if (failed)
        return -1;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        failed = true;
        return -1;
    }
    initialized = true;
    return 0;
}

int js_http_request(const char *method, const char *url, const char *header,
                    const char *payload, int timeout, js_http_body *body,
                    long *status, char *error, size_t error_size)
{
    CURL *curl = curl_easy_init();
    if (!curl) {
        snprintf(error, error_size, "curl init failed");
        return -1;
    }

    struct curl_slist *headers = NULL;
    if (header && !(headers = curl_slist_append(headers, header))) {
        snprintf(error, error_size, "out of memory");
        curl_easy_cleanup(curl);
        return -1;
    }
    if (payload) {
        struct curl_slist *extended =
            curl_slist_append(headers, "Content-Type: application/json");
        if (!extended) {
            curl_slist_free_all(headers);
            snprintf(error, error_size, "out of memory");
            curl_easy_cleanup(curl);
            return -1;
        }
        headers = extended;
    }

    int connect_timeout = timeout < JS_HTTP_CONNECT_TIMEOUT ? timeout
                                                            : JS_HTTP_CONNECT_TIMEOUT;

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, (long)timeout);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, (long)connect_timeout);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "vlc-jumpskip/0.3");
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, body_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, body);
    if (headers)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    if (payload) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)strlen(payload));
    } else if (method && strcmp(method, "POST") == 0) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, 0L);
    }

    CURLcode code = curl_easy_perform(curl);
    if (code == CURLE_OK)
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, status);

    if (code != CURLE_OK) {
        if (body->too_large)
            snprintf(error, error_size, "response exceeds %lu bytes",
                     (unsigned long)JS_HTTP_BODY_LIMIT);
        else
            snprintf(error, error_size, "%s", curl_easy_strerror(code));
    }

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return code == CURLE_OK ? 0 : -1;
}
