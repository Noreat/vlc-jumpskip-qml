#include "jumpskip/util.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

static int g_log_level = JS_LOG_INFO;

void js_log_set_level(int level)
{
    g_log_level = level;
}

int js_log_level(void)
{
    return g_log_level;
}

void js_logv(int level, const char *fmt, va_list ap)
{
    if (level > g_log_level)
        return;
    static const char *const names[] = {"error", "warn", "info", "debug"};
    if (level < 0 || level > JS_LOG_DEBUG)
        level = JS_LOG_INFO;
    fprintf(stderr, "jumpskip: %s: ", names[level]);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
}

void js_log(int level, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    js_logv(level, fmt, ap);
    va_end(ap);
}

uint64_t js_hash_fnv1a(const char *data, size_t len)
{
    uint64_t hash = 1469598103934665603ULL;
    for (size_t i = 0; i < len; i++) {
        hash ^= (unsigned char)data[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

char *js_strdup(const char *value)
{
    if (!value)
        return NULL;
    size_t length = strlen(value) + 1;
    char *copy = malloc(length);
    if (copy)
        memcpy(copy, value, length);
    return copy;
}

char *js_asprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    va_list copy;
    va_copy(copy, ap);
    int needed = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (needed < 0) {
        va_end(ap);
        return NULL;
    }
    char *buffer = malloc((size_t)needed + 1);
    if (buffer)
        vsnprintf(buffer, (size_t)needed + 1, fmt, ap);
    va_end(ap);
    return buffer;
}

int js_mkdir_p(const char *path)
{
    if (!path || !*path)
        return -1;
    char *work = js_strdup(path);
    if (!work)
        return -1;
    for (char *p = work + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = '\0';
        if (mkdir(work, 0755) != 0 && errno != EEXIST) {
            free(work);
            return -1;
        }
        *p = '/';
    }
    int rc = 0;
    if (mkdir(work, 0755) != 0 && errno != EEXIST)
        rc = -1;
    free(work);
    return rc;
}

char *js_path_join(const char *base, const char *name)
{
    if (!base || !*base)
        return js_strdup(name ? name : "");
    if (!name || !*name)
        return js_strdup(base);
    size_t base_len = strlen(base);
    bool slash = base[base_len - 1] == '/';
    return js_asprintf("%s%s%s", base, slash ? "" : "/", name);
}

char *js_expand_home(const char *path)
{
    if (!path)
        return NULL;
    if (path[0] != '~')
        return js_strdup(path);
    if (path[1] != '\0' && path[1] != '/')
        return NULL;
    const char *home = getenv("HOME");
    if (!home || !*home)
        return NULL;
    return js_asprintf("%s%s", home, path + 1);
}

static char *xdg_path(const char *env_name, const char *fallback_suffix)
{
    const char *base = getenv(env_name);
    if (base && *base)
        return js_path_join(base, "vlc-jumpskip");
    const char *home = getenv("HOME");
    if (!home || !*home)
        return NULL;
    return js_asprintf("%s/%s/vlc-jumpskip", home, fallback_suffix);
}

char *js_default_cache_dir(void)
{
    return xdg_path("XDG_CACHE_HOME", ".cache");
}

char *js_default_config_dir(void)
{
    return xdg_path("XDG_CONFIG_HOME", ".config");
}

int64_t js_now_sec(void)
{
    return (int64_t)time(NULL);
}

bool js_str_ieq(const char *a, const char *b)
{
    if (!a || !b)
        return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

char *js_trim(char *text)
{
    if (!text)
        return text;
    while (*text && isspace((unsigned char)*text))
        text++;
    size_t length = strlen(text);
    while (length > 0 && isspace((unsigned char)text[length - 1]))
        text[--length] = '\0';
    return text;
}
