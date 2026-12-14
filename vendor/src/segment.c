/*
 * Segment helpers: names, sorting and lookup of the segment containing a
 * playback position.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "jumpskip/segment.h"

#include <string.h>

static char segment_lower(char c)
{
    if (c >= 'A' && c <= 'Z')
        return (char)(c - 'A' + 'a');
    return c;
}

/* Compares two kind names, ignoring case and '-', '_' and ' ' separators. */
static bool segment_name_equal(const char *a, const char *b)
{
    size_t i = 0;
    size_t j = 0;

    for (;;) {
        while (a[i] == '-' || a[i] == '_' || a[i] == ' ')
            i++;
        while (b[j] == '-' || b[j] == '_' || b[j] == ' ')
            j++;
        if (a[i] == '\0' || b[j] == '\0')
            return a[i] == '\0' && b[j] == '\0';
        if (segment_lower(a[i]) != segment_lower(b[j]))
            return false;
        i++;
        j++;
    }
}

const char *js_segment_kind_name(js_segment_kind kind)
{
    switch (kind) {
    case JS_SEG_INTRO:
        return "intro";
    case JS_SEG_RECAP:
        return "recap";
    case JS_SEG_OUTRO:
        return "outro";
    case JS_SEG_PREVIEW:
        return "preview";
    case JS_SEG_POST_CREDITS:
        return "post_credits";
    default:
        break;
    }
    return "unknown";
}

bool js_segment_kind_parse(const char *name, js_segment_kind *out)
{
    if (!name || !out)
        return false;
    for (int kind = 0; kind < JS_SEG_KIND_COUNT; kind++) {
        if (segment_name_equal(name, js_segment_kind_name((js_segment_kind)kind))) {
            *out = (js_segment_kind)kind;
            return true;
        }
    }
    return false;
}

void js_segments_sort(js_segment *segments, size_t count)
{
    if (!segments)
        return;
    for (size_t i = 1; i < count; i++) {
        js_segment current = segments[i];
        size_t j = i;

        while (j > 0 && segments[j - 1].start > current.start) {
            segments[j] = segments[j - 1];
            j--;
        }
        segments[j] = current;
    }
}

int js_match_position(const js_segment *segments, size_t count, double position, double epsilon)
{
    int best = -1;
    double best_start = 0.0;

    if (!segments || count == 0)
        return -1;
    for (size_t i = 0; i < count; i++) {
        double begin = segments[i].start - epsilon;
        double finish = segments[i].end + epsilon;

        if (!(position >= begin) || !(position < finish))
            continue;
        /* Overlaps: the later start wins, an equal start keeps the later index. */
        if (best < 0 || segments[i].start > best_start ||
            (segments[i].start == best_start && (int)i > best)) {
            best = (int)i;
            best_start = segments[i].start;
        }
    }
    return best;
}

double js_match_remaining(const js_segment *segments, size_t count, double position)
{
    int index = js_match_position(segments, count, position, 0.0);
    double remaining;

    if (index < 0)
        return 0.0;
    remaining = segments[index].end - position;
    return remaining > 0.0 ? remaining : 0.0;
}
