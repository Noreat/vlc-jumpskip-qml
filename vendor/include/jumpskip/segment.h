#ifndef JUMPSKIP_SEGMENT_H
#define JUMPSKIP_SEGMENT_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    JS_SEG_INTRO = 0,
    JS_SEG_RECAP,
    JS_SEG_OUTRO,
    JS_SEG_PREVIEW,
    JS_SEG_POST_CREDITS,
    JS_SEG_KIND_COUNT,
} js_segment_kind;

typedef struct {
    js_segment_kind kind;
    double start;         /* seconds */
    double end;           /* seconds, exclusive */
    char   provider[24];  /* "introdb", "theintrodb", "skipdb", "aniskip", "chapters" */
} js_segment;

const char *js_segment_kind_name(js_segment_kind kind);
bool js_segment_kind_parse(const char *name, js_segment_kind *out);

/*
 * Returns the index of the segment containing position, or -1 when the
 * position is not inside any segment. epsilon widens both boundaries.
 */
int js_match_position(const js_segment *segments, size_t count, double position, double epsilon);

/*
 * Seconds left until the containing segment ends, or 0 when outside.
 */
double js_match_remaining(const js_segment *segments, size_t count, double position);

/* Sort by start time; stable enough for equal starts. */
void js_segments_sort(js_segment *segments, size_t count);

#endif
