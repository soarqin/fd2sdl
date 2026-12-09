/* 宿主文件边界。配置、存档和取证共用路径保护。 */
#include "host_files.h"
#include "asset_io.h"
#include "platform/host.h"
#include <SDL3/SDL.h>
#ifndef SDL_PLATFORM_EMSCRIPTEN
#include "game_zip.h"
#endif
#include <errno.h>
#include <stdlib.h>
#include <string.h>

SDL_IOStream *fd_open_asset(const char *path) {
#ifndef SDL_PLATFORM_EMSCRIPTEN
    size_t length;
    const void *bytes = fd2_zip_asset(path, &length);
    if (bytes) return SDL_IOFromConstMem(bytes, length);
#endif
    return SDL_IOFromFile(path, "rb");
}

bool fd_asset_present(const char *path) {
#ifndef SDL_PLATFORM_EMSCRIPTEN
    size_t length;
    if (fd2_zip_asset(path, &length)) return length != 0;
#endif
    SDL_PathInfo info;
    return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE && info.size;
}

void *fd2_read_asset_file(const char *path, size_t maximum, size_t *size) {
    if (!path || !size) { errno = EINVAL; return NULL; }
#ifndef SDL_PLATFORM_EMSCRIPTEN
    size_t length;
    const void *asset = fd2_zip_asset(path, &length);
    if (asset) {
        if (length > maximum) { errno = EINVAL; return NULL; }
        void *bytes = SDL_malloc(length);
        if (!bytes) { errno = ENOMEM; return NULL; }
        memcpy(bytes, asset, length);
        *size = length;
        return bytes;
    }
#endif
    FILE *file = fd2_open_read(path);
    if (!file) return NULL;
    long length_on_disk;
    if (fseek(file, 0, SEEK_END) != 0 || (length_on_disk = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0) {
        int error = errno;
        fclose(file);
        errno = error;
        return NULL;
    }
    if ((uintmax_t)length_on_disk > maximum) {
        fclose(file);
        errno = EINVAL;
        return NULL;
    }
    size_t length_to_read = (size_t)length_on_disk;
    void *bytes = SDL_malloc(length_to_read ? length_to_read : 1);
    if (!bytes) { fclose(file); errno = ENOMEM; return NULL; }
    size_t got = fread(bytes, 1, length_to_read, file);
    int closed = fclose(file);
    if (got != length_to_read || closed != 0) {
        SDL_free(bytes);
        errno = EIO;
        return NULL;
    }
    *size = length_to_read;
    return bytes;
}

char *fd2_parent_directory(const char *path) {
    const char *name = fd2_filename(path);
    return name != path ? SDL_strndup(path, (size_t)(name - path)) : SDL_strdup(".");
}

static bool game_asset(const char *path, const fd2_output_policy *policy) {
    if (!path) return false;
    const char *name = fd2_filename(path);
    for (size_t i = 0; i < policy->asset_count; ++i)
        if (SDL_strcasecmp(name, policy->asset_names[i]) == 0) return true;
    return false;
}

static bool outside_game(const char *directory, const char *existing, const fd2_output_policy *policy,
                         const char *output) {
    if ((policy->asset_count && !policy->asset_names) ||
        (policy->read_only_count && !policy->read_only_roots)) return false;
    const char *roots[] = {"original_game", policy->game_dir};
    for (size_t i = 0; i < SDL_arraysize(roots) + policy->read_only_count; ++i) {
        const char *path = i < SDL_arraysize(roots) ? roots[i] :
                           policy->read_only_roots[i - SDL_arraysize(roots)];
        if (i >= SDL_arraysize(roots) && (!path || !*path)) return false;
        bool missing;
#ifndef SDL_PLATFORM_EMSCRIPTEN
        const char *zip = fd_zip_container(path);
        if (zip) path = zip;
#endif
        char *root = fd2_resolved_path(path, &missing);
        bool ok = root ? !fd2_path_within(directory, root) && (!existing || !fd2_path_within(existing, root)) : missing;
        if (!ok && root && i == 1) {
            /* 数据放在工作目录时，配置、存档和取证仍能写入，游戏资源保持只读。 */
            char *cwd = fd2_resolved_path(".", &missing);
            ok = cwd && fd2_path_within(root, cwd) && fd2_path_within(cwd, root) &&
                !game_asset(output, policy) && !game_asset(existing, policy);
            free(cwd);
        }
        free(root);
        if (!ok) return false;
    }
    return true;
}

char *fd2_capture_directory_with_policy(const char *path, const fd2_output_policy *policy) {
    if (!policy || !policy->game_dir) return NULL;
    bool missing;
    char *dir = fd2_resolved_path(path, &missing);
    if (!dir) return NULL;
    /* 既有 PCM 证据协议还保护任一名为 original_game 的祖先目录。 */
    bool ok = outside_game(dir, NULL, policy, NULL);
    for (const char *at = dir; ok && *at;) {
        at += strspn(at, fd2_path_separators);
        size_t n = strcspn(at, fd2_path_separators);
        ok = n != 13 || !fd2_path_component_equal(at, "original_game", n);
        at += n;
    }
    if (ok) return dir;
    SDL_SetError("protected capture directory: %s", path);
    free(dir);
    return NULL;
}

bool fd2_can_replace_file_with_policy(const char *path, const fd2_output_policy *policy) {
    if (!path || !*path || !policy || !policy->game_dir || !fd2_valid_output_path(path)) return false;
    char *parent = fd2_parent_directory(path);
    bool missing;
    char *directory = parent ? fd2_resolved_path(parent, &missing) : NULL;
    SDL_free(parent);
    char *existing = fd2_resolved_path(path, &missing);
    bool ok = directory && (existing || missing) && outside_game(directory, existing, policy, path);
    free(directory);
    free(existing);
    if (!ok) SDL_SetError("protected or inaccessible output path: %s", path);
    return ok;
}


fd2_replace_result fd2_replace_file_with_policy(const char *path, const void *data,
                                                size_t size, const fd2_output_policy *policy) {
    if (!data || !fd2_can_replace_file_with_policy(path, policy)) return FD2_REPLACE_FAILED;
    return fd2_write_atomic(path, data, size);
}
