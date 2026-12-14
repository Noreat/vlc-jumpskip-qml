#include "jumpskip/config.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jumpskip/util.h"

void js_config_init(js_config *config)
{
    if (!config)
        return;
    memset(config, 0, sizeof(*config));
    config->cache_dir = NULL;
    config->ttl_days = 30;
    config->empty_ttl_days = 3;
    config->max_entries = 2000;
    config->max_age_days = 180;
    config->auto_skip = false;
    config->epsilon = 1.0;
    js_provider_config_init(&config->providers);
}

void js_config_free(js_config *config)
{
    if (!config)
        return;
    free(config->cache_dir);
    config->cache_dir = NULL;
    js_provider_config_free(&config->providers);
}

char *js_config_default_path(void)
{
    char *dir = js_default_config_dir();
    if (!dir)
        return NULL;
    char *path = js_path_join(dir, "config.ini");
    free(dir);
    return path;
}

static void set_string(char **target, const char *value)
{
    char *copy = js_strdup(value);
    if (!copy)
        return;
    free(*target);
    *target = copy;
}

static bool parse_bool(const char *value, bool fallback)
{
    if (!value)
        return fallback;
    if (js_str_ieq(value, "yes") || js_str_ieq(value, "true") ||
        js_str_ieq(value, "on") || strcmp(value, "1") == 0)
        return true;
    if (js_str_ieq(value, "no") || js_str_ieq(value, "false") ||
        js_str_ieq(value, "off") || strcmp(value, "0") == 0)
        return false;
    return fallback;
}

static int parse_int(const char *value, int fallback)
{
    if (!value || !*value)
        return fallback;
    char *end = NULL;
    errno = 0;
    long parsed = strtol(value, &end, 10);
    if (errno != 0 || end == value || *js_trim(end) != '\0')
        return fallback;
    if (parsed < 0)
        return fallback;
    if (parsed > 1000000)
        parsed = 1000000;
    return (int)parsed;
}

static int apply(js_config *config, const char *section, const char *key, const char *value)
{
    if (strcmp(section, "cache") == 0) {
        if (strcmp(key, "dir") == 0) {
            set_string(&config->cache_dir, value);
        } else if (strcmp(key, "ttl_days") == 0) {
            config->ttl_days = parse_int(value, config->ttl_days);
        } else if (strcmp(key, "empty_ttl_days") == 0) {
            config->empty_ttl_days = parse_int(value, config->empty_ttl_days);
        } else if (strcmp(key, "max_entries") == 0) {
            config->max_entries = parse_int(value, config->max_entries);
        } else if (strcmp(key, "max_age_days") == 0) {
            config->max_age_days = parse_int(value, config->max_age_days);
        }
    } else if (strcmp(section, "providers") == 0) {
        if (strcmp(key, "theintrodb_key") == 0 || strcmp(key, "theintrodb_api_key") == 0) {
            set_string(&config->providers.theintrodb_key, value);
        } else if (strcmp(key, "introdb_key") == 0 || strcmp(key, "introdb_api_key") == 0) {
            set_string(&config->providers.introdb_key, value);
        } else if (strcmp(key, "skipdb_key") == 0 || strcmp(key, "skipdb_api_key") == 0) {
            set_string(&config->providers.skipdb_key, value);
        } else if (strcmp(key, "tmdb_key") == 0 || strcmp(key, "tmdb_api_key") == 0) {
            set_string(&config->providers.tmdb_key, value);
        } else if (strcmp(key, "priority_tv") == 0) {
            set_string(&config->providers.priority_tv, value);
        } else if (strcmp(key, "priority_movie") == 0) {
            set_string(&config->providers.priority_movie, value);
        } else if (strcmp(key, "priority_anime") == 0) {
            set_string(&config->providers.priority_anime, value);
        } else if (strcmp(key, "timeout_sec") == 0) {
            config->providers.timeout_sec = parse_int(value, config->providers.timeout_sec);
        }
    } else if (strcmp(section, "skip") == 0) {
        if (strcmp(key, "auto_skip") == 0) {
            config->auto_skip = parse_bool(value, config->auto_skip);
        } else if (strcmp(key, "epsilon") == 0) {
            char *end = NULL;
            double parsed = strtod(value, &end);
            if (end != value && parsed >= 0.0 && parsed < 60.0)
                config->epsilon = parsed;
        }
    }
    return 0;
}

int js_config_load(js_config *config, const char *path)
{
    if (!config)
        return -1;
    if (!path)
        path = "";
    FILE *handle = path[0] ? fopen(path, "r") : NULL;
    if (!handle) {
        if (path[0] && errno != ENOENT) {
            js_log(JS_LOG_WARN, "cannot read %s: %s", path, strerror(errno));
            return -1;
        }
        return 0;
    }

    char section[32] = "";
    char line[1024];
    int result = 0;
    while (fgets(line, sizeof(line), handle)) {
        char *text = js_trim(line);
        if (*text == '\0' || *text == '#' || *text == ';')
            continue;
        if (*text == '[') {
            char *end = strchr(text, ']');
            if (end) {
                *end = '\0';
                snprintf(section, sizeof(section), "%s", js_trim(text + 1));
            }
            continue;
        }
        char *equals = strchr(text, '=');
        if (!equals)
            continue;
        *equals = '\0';
        char *key = js_trim(text);
        char *value = js_trim(equals + 1);
        apply(config, section, key, value);
    }
    if (ferror(handle))
        result = -1;
    fclose(handle);

    if (config->providers.timeout_sec <= 0)
        config->providers.timeout_sec = 8;
    return result;
}
