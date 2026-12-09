/* 宿主文件边界。配置与 FD2.SAV 共用 UTF-8 路径及同目录原子替换。 */
#if defined(__APPLE__)
/* Darwin 的严格 X/Open 模式会隐藏 O_NOFOLLOW 和 BSD flock。 */
#define _DARWIN_C_SOURCE
#else
#define _XOPEN_SOURCE 700
#endif
#include "common/fs/host_files.h"
#include "platform/host.h"
#include "sync.h"
#include <SDL3/SDL.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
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
    if (strncmp(path, root, n) == 0 && (path[n] == '/' || !path[n])) return true;

    /* 大小写不敏感的挂载会保留 realpath 的输入拼写，按目录身份核对别名。 */
    struct stat root_info;
    char ancestor[PATH_MAX];
    size_t length = strlen(path);
    if (length >= sizeof(ancestor) || stat(root, &root_info) != 0) return false;
    memcpy(ancestor, path, length + 1);

    for (;;) {
        struct stat info;
        if (stat(ancestor, &info) == 0 && info.st_dev == root_info.st_dev && info.st_ino == root_info.st_ino)
            return true;
        char *separator = strrchr(ancestor, '/');
        if (!separator || separator == ancestor) break;
        *separator = '\0';
    }
    return false;
}

const char *fd2_filename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

const char fd2_path_separators[] = "/";
bool fd2_path_component_equal(const char *part, const char *name, size_t size) {
    return strncmp(part, name, size) == 0;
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

intptr_t fd2_try_lock_file(const char *path) {
    int file = open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    if (file >= 0) {
        struct stat info;
        if (fstat(file, &info) == 0 && S_ISREG(info.st_mode) && info.st_size == 0 &&
            flock(file, LOCK_EX | LOCK_NB) == 0) return file;
        close(file);
    }
    SDL_SetError("Cannot lock save for update (%s)", path);
    return -1;
}

void fd2_unlock_file(intptr_t lock) {
    close((int)lock);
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

fd2_replace_result fd2_write_atomic(const char *path, const void *data, size_t size) {
    size_t path_len = strlen(path);
    static const char suffix[] = ".tmp.XXXXXX";
    if (path_len > SIZE_MAX - sizeof(suffix)) {
        return FD2_REPLACE_FAILED;
    }
    char *tmp_path = malloc(path_len + sizeof(suffix));
    if (!tmp_path) {
        return FD2_REPLACE_FAILED;
    }
    memcpy(tmp_path, path, path_len);
    memcpy(tmp_path + path_len, suffix, sizeof(suffix));
    /* mkstemp 在目标同目录以 O_CREAT|O_EXCL 建立 0600 文件，不跟随预置
     * 符号链接，也不与另一个 writer 共享固定临时路径。 */
    int fd = mkstemp(tmp_path);
    if (fd < 0) {
        free(tmp_path);
        return FD2_REPLACE_FAILED;
    }
    FILE *file = fdopen(fd, "wb");
    fd2_replace_result result = FD2_REPLACE_FAILED;
    if (!file) {
        (void)close(fd);
    } else {
        size_t written = fwrite(data, 1, size, file);
        int sync_result = fflush(file);
        if (sync_result == 0) sync_result = fd2_sync_before_replace(fd);
        int close_result = fclose(file);
        if (written == size && sync_result == 0 && close_result == 0 && rename(tmp_path, path) == 0)
            result = sync_parent_directory(path) == 0 ? FD2_REPLACE_OK : FD2_REPLACE_UNSYNCED;
    }
    if (result == FD2_REPLACE_FAILED)
        (void)remove(tmp_path);
    free(tmp_path);
    return result;
}
