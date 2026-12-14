#ifndef JUMPSKIP_HTTP_H
#define JUMPSKIP_HTTP_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char  *data;
    size_t length;
    size_t capacity;
    bool   too_large;
} js_http_body;

void js_http_body_free(js_http_body *body);

/* Initializes libcurl once; safe to call repeatedly. Returns 0 on success. */
int js_http_init(void);

/*
 * Performs one HTTP request. payload != NULL turns the request into a POST
 * with Content-Type application/json. header is an optional single header
 * line (for example an authentication header).
 *
 * Returns 0 when a response was received (check *status), -1 on transport
 * errors with a message in error.
 */
int js_http_request(const char *method, const char *url, const char *header,
                    const char *payload, int timeout, js_http_body *body,
                    long *status, char *error, size_t error_size);

#endif
