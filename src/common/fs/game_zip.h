#ifndef FD2_GAME_ZIP_H
#define FD2_GAME_ZIP_H
#include <stdbool.h>
#include <stddef.h>

enum {
    FD2_GAME_ZIP_MAX_BYTES = 128 * 1024 * 1024,
    FDPS_GAME_ZIP_MAX_BYTES = 512 * 1024 * 1024
};

bool fd2_asset_source_is_file(const char *path);
typedef struct fd_game_zip fd_game_zip;
/* names 为可长期引用的相对路径。多个场景共用一份媒体，最后一次释放时回收。 */
fd_game_zip *fd_zip_acquire(const char *path, const char *const *names, int count, int limit);
void fd_zip_release(fd_game_zip *archive);
const char *fd_zip_container(const char *path);
bool fd2_zip_load_assets(const char *path, bool mount, const char *const *names, int count);
void fd2_zip_unmount(void);
const void *fd2_zip_asset(const char *path, size_t *size);
#endif
