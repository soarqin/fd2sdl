/* 宿主文件边界。配置与 FD2.SAV 共用 UTF-8 路径及同目录原子替换。 */
#include "host_files.h"
#include "platform/host.h"
#include "settings.h"
#ifndef SDL_PLATFORM_EMSCRIPTEN
#include "game_zip.h"
#endif
#include <errno.h>
#include <stdlib.h>
#include <string.h>

void *fd2_read_asset_file(const char *path, size_t maximum, size_t *size) {
    if (!path) { errno = EINVAL; return NULL; }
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

static bool game_asset(const char *path) {
    if (!path) return false;
    const char *name = fd2_filename(path);
    for (size_t i = 0; i < FD2_ASSET_COUNT; ++i)
        if (SDL_strcasecmp(name, fd2_asset_names[i]) == 0) return true;
    return false;
}

static bool outside_game(const char *directory, const char *existing, const char *game_dir,
                         const char *output) {
    const char *roots[] = {"original_game", game_dir};
    for (size_t i = 0; i < SDL_arraysize(roots); ++i) {
        bool missing;
        char *root = fd2_resolved_path(roots[i], &missing);
        bool ok = root ? !fd2_path_within(directory, root) && (!existing || !fd2_path_within(existing, root)) : missing;
        if (!ok && root && i == 1) {
            /* 数据放在工作目录时，配置、存档和取证仍能写入，游戏资源保持只读。 */
            char *cwd = fd2_resolved_path(".", &missing);
            ok = cwd && fd2_path_within(root, cwd) && fd2_path_within(cwd, root) &&
                !game_asset(output) && !game_asset(existing);
            free(cwd);
        }
        free(root);
        if (!ok) return false;
    }
    return true;
}

char *fd2_capture_directory(const char *path, const char *game_dir) {
    bool missing;
    char *dir = fd2_resolved_path(path, &missing);
    if (!dir) return NULL;
    /* 既有 PCM 证据协议还保护任一名为 original_game 的祖先目录。 */
    bool ok = outside_game(dir, NULL, game_dir, NULL);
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

static bool writable_destination(const char *path, const char *game_dir) {
    if (!fd2_valid_output_path(path)) return false;
    char *parent = fd2_parent_directory(path);
    bool missing;
    char *directory = parent ? fd2_resolved_path(parent, &missing) : NULL;
    SDL_free(parent);
    char *existing = fd2_resolved_path(path, &missing);
    bool ok = directory && (existing || missing) && outside_game(directory, existing, game_dir, path);
    free(directory);
    free(existing);
    if (!ok) SDL_SetError("protected or inaccessible output path: %s", path);
    return ok;
}


fd2_replace_result fd2_replace_file(const char *path, const void *data, size_t size, const char *game_dir) {
    if (!path || !*path || !data || !game_dir || !writable_destination(path, game_dir))
        return FD2_REPLACE_FAILED;
    return fd2_write_atomic(path, data, size);
}
