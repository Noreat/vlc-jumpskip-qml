#ifndef JUMPSKIP_UTIL_H
#define JUMPSKIP_UTIL_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Log levels, ordered by severity. */
enum {
    JS_LOG_ERROR = 0,
    JS_LOG_WARN  = 1,
    JS_LOG_INFO  = 2,
    JS_LOG_DEBUG = 3,
};

void js_log_set_level(int level);
int js_log_level(void);
void js_log(int level, const char *fmt, ...);
void js_logv(int level, const char *fmt, va_list ap);

/* FNV-1a 64 bit. Stable across runs and platforms. */
uint64_t js_hash_fnv1a(const char *data, size_t len);

char *js_strdup(const char *value);
char *js_asprintf(const char *fmt, ...);

/* Creates every missing directory component. Returns 0 on success. */
int js_mkdir_p(const char *path);

/* Joins two path fragments with a single '/'. Caller frees. */
char *js_path_join(const char *base, const char *name);

/* XDG base directory: $XDG_CACHE_HOME/vlc-jumpskip or ~/.cache/vlc-jumpskip. */
char *js_default_cache_dir(void);
/* XDG config directory: $XDG_CONFIG_HOME/vlc-jumpskip or ~/.config/vlc-jumpskip. */
char *js_default_config_dir(void);
/* Expands a leading ~ to $HOME. Caller frees. Returns NULL when ~ is used without HOME. */
char *js_expand_home(const char *path);

int64_t js_now_sec(void);

/* Case-insensitive suffix check ("mkv" matches "Foo.MKV"). */
bool js_str_ieq(const char *a, const char *b);

/* Trims leading and trailing whitespace in place and returns the new start. */
char *js_trim(char *text);

#endif
