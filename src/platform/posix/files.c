/* 宿主文件边界。配置与 FD2.SAV 共用 UTF-8 路径及同目录原子替换。 */
#define _XOPEN_SOURCE 700
#include "host_files.h"
#include "platform/host.h"
#include <SDL3/SDL.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

FILE *fd2_open_read(const char *path) {
    return fopen(path, "rb");
}

/* SDL_GetPathInfo 不公开解析后的目标名。只有文件系统确认为缺失才能跳过。 */
char *fd2_resolved_path(const char *path, bool *missing) {
    *missing = false;
    char *out = realpath(path, NULL);
    *missing = !out && errno == ENOENT;
    return out;
}

bool fd2_path_within(const char *path, const char *root) {
    size_t n = strlen(root);
    while (n && root[n-1] == '/') --n;
    return strncmp(path, root, n) == 0 && (path[n] == '/' || !path[n]);
}

const char *fd2_filename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

char *fd2_parent_directory(const char *path) {
    const char *name = fd2_filename(path);
    return name != path ? SDL_strndup(path, (size_t)(name - path)) : SDL_strdup(".");
}

bool fd2_valid_output_path(const char *path) {
    (void)path;
    return true;
}

FILE *fd2_create_exclusive(const char *path) {
    return fopen(path,"wbx");
}
int fd2_flush_close(FILE *file) {
    int ok=!ferror(file)&&fflush(file)==0;
    if(ok)ok=fsync(fileno(file))==0;
    if(fclose(file))ok=0;
    return ok?0:-1;
}
bool fd2_publish_exclusive(const char *tmp, const char *path) {
    if (link(tmp, path)) return false;
    unlink(tmp);
    return true;
}

unsigned fd2_process_id(void) {
    return (unsigned)getpid();
}

static int sync_parent_directory(const char *path) {
    if (!path || path[0] == '\0') return -1;
    char *directory = fd2_parent_directory(path);
    if (!directory) return -1;
    int flags = O_RDONLY;
#ifdef O_DIRECTORY
    flags |= O_DIRECTORY;
#endif
    int fd = open(directory, flags);
    SDL_free(directory);
    if (fd < 0) return -1;
    int sync_result = fsync(fd);
    int close_result = close(fd);
    return sync_result == 0 && close_result == 0 ? 0 : -1;
}

int fd2_write_atomic(const char *path, const void *data, size_t size) {
    size_t path_len = strlen(path);
    static const char suffix[] = ".tmp.XXXXXX";
    if (path_len > SIZE_MAX - sizeof(suffix)) {
        return -1;
    }
    char *tmp_path = malloc(path_len + sizeof(suffix));
    if (!tmp_path) {
        return -1;
    }
    memcpy(tmp_path, path, path_len);
    memcpy(tmp_path + path_len, suffix, sizeof(suffix));
    /* mkstemp 在目标同目录以 O_CREAT|O_EXCL 建立 0600 文件，不跟随预置
     * 符号链接，也不与另一个 writer 共享固定临时路径。 */
    int fd = mkstemp(tmp_path);
    if (fd < 0) {
        free(tmp_path);
        return -1;
    }
    FILE *file = fdopen(fd, "wb");
    int result = 0;
    if (!file) {
        (void)close(fd);
        result = -1;
    } else {
        size_t written = fwrite(data, 1, size, file);
        int sync_result = fflush(file);
        /* IDBFS 的 fsync 同步整个挂载点，只在 rename 后同步。 */
#ifndef __EMSCRIPTEN__
        if (sync_result == 0) sync_result = fsync(fd);
#endif
        int close_result = fclose(file);
        result = written == size && sync_result == 0 && close_result == 0 ? 0 : -1;
    }
    if (result == 0 && rename(tmp_path, path) != 0) {
        result = -1;
    } else if (result == 0 && sync_parent_directory(path) != 0) {
        /* 替换已完成，仍需向调用方报告持久化失败。 */
        result = -1;
    }
    if (result != 0)
        (void)remove(tmp_path);
    free(tmp_path);
    return result;
}
