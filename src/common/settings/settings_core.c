#include "settings_core.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

enum { CONFIG_MAX_BYTES = 4 * 1024 * 1024 };

bool fd_setting_assign(const fd_setting *item, const char *value) {
    if (item->capacity) {
        if (strlen(value) >= item->capacity || strpbrk(value, "\r\n") ||
            (!*value && *item->initial)) return false;
        SDL_strlcpy(item->value, value, item->capacity);
    } else if (item->choices) {
        const char *option = item->choices;
        for (int i = 0; option; ++i) {
            size_t n = strcspn(option, "|");
            if (strlen(value) == n && !SDL_strncasecmp(value, option, n)) {
                *(int *)item->value = i;
                return true;
            }
            option = option[n] ? option + n + 1 : NULL;
        }
        return false;
    } else {
        char *end;
        long n = strtol(value, &end, 10);
        if (end == value || *end) return false;
        if (n < item->min || n > item->max)
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[%s] %s: %s outside %d..%d",
                        item->section, item->key, value, item->min, item->max);
        *(int *)item->value = (int)SDL_clamp(n, item->min, item->max);
    }
    return true;
}

const char *fd_setting_text(const fd_setting *item, char number[32]) {
    if (item->capacity) return item->value;
    int value = *(const int *)item->value;
    if (item->choices) {
        if (value < 0) return "";
        const char *at = item->choices;
        for (int i = 0; i < value; ++i) {
            const char *sep = strchr(at, '|');
            if (!sep) return "";
            at = sep + 1;
        }
        snprintf(number, 32, "%.*s", (int)strcspn(at, "|"), at);
    } else snprintf(number, 32, "%d", value);
    return number;
}

static char *config_path(const fd_game_profile *profile) {
    const char *portable = profile->config_filename;
    if (profile->portable_config || SDL_GetPathInfo(portable, NULL)) return SDL_strdup(portable);
    char *pref = SDL_GetPrefPath(profile->name, profile->name);
    char *path = NULL;
    if (pref) SDL_asprintf(&path, "%s%s", pref, portable);
    SDL_free(pref);
    return path;
}

bool fd_config_file_open(fd_config_file *file, const fd_game_profile *profile, int *argc, char **argv) {
    *file = (fd_config_file){0};
    const char *path = SDL_getenv(profile->config_environment);
    bool disabled = path && !SDL_strcasecmp(path, "none");
    int keep = 1;
    for (int i = 1; i < *argc; ++i) {
        if (!strcmp(argv[i], "--config")) {
            if (++i >= *argc || !*argv[i] || !strncmp(argv[i], "--", 2))
                return SDL_SetError("--config requires a path");
            path = argv[i];
            disabled = false;
        } else if (!strcmp(argv[i], "--no-config")) disabled = true;
        else if (!strcmp(argv[i], "--setup")) file->setup = true;
        else argv[keep++] = argv[i];
    }
    argv[keep] = NULL;
    *argc = keep;
    if (disabled) return true;
    file->path = path && *path ? SDL_strdup(path) : config_path(profile);
    if (!file->path) return false;
    FILE *f = fd2_open_read(file->path);
    if (!f && errno == ENOENT) return true;
    file->found = true;
    if (f && !fseek(f, 0, SEEK_END)) {
        long size = ftell(f);
        if (size >= 0 && size <= CONFIG_MAX_BYTES && !fseek(f, 0, SEEK_SET)) {
            char *source = SDL_malloc((size_t)size + 1);
            if (source && fread(source, 1, size, f) == (size_t)size && !memchr(source, 0, size)) {
                source[size] = 0;
                file->source = source;
                fclose(f);
                return true;
            }
            SDL_free(source);
        }
    }
    if (f) fclose(f);
    file->unreadable = true;
    return true;
}

fd2_replace_result fd_config_file_write(fd_config_file *file,
                                       bool (*serialize)(const char *, SDL_IOStream *, void *),
                                       void *userdata,
                                       const fd2_output_policy *policy) {
    if (!file->path || file->unreadable) {
        SDL_SetError("configuration is read-only");
        return FD2_REPLACE_FAILED;
    }
    SDL_IOStream *out = SDL_IOFromDynamicMem();
    if (!out) return FD2_REPLACE_FAILED;
    bool ok = serialize(file->source, out, userdata);
    Sint64 size = SDL_GetIOSize(out);
    if (size > CONFIG_MAX_BYTES) ok = SDL_SetError("configuration exceeds the 4 MiB limit");
    void *bytes = SDL_GetPointerProperty(SDL_GetIOProperties(out), SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, NULL);
    char *saved = NULL;
    if (ok && size == 0) saved = SDL_strdup("");
    else if (ok && size > 0 && bytes) {
        if (memchr(bytes, 0, (size_t)size)) SDL_SetError("configuration contains a NUL byte");
        else saved = SDL_strndup(bytes, (size_t)size);
    }
    SDL_CloseIO(out);
    if (!saved) return FD2_REPLACE_FAILED;
    fd2_replace_result result = fd2_replace_file_with_policy(file->path, saved, (size_t)size, policy);
    if (result == FD2_REPLACE_FAILED) {
        SDL_free(saved);
        return result;
    }
    /* rename 后重新打开已能读到新配置；放弃编辑也必须恢复到同一份。 */
    SDL_free(file->source);
    file->source = saved;
    file->found = true;
    return result;
}

void fd_config_file_close(fd_config_file *file) {
    SDL_free(file->path);
    SDL_free(file->source);
    *file = (fd_config_file){0};
}
