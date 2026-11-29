#ifndef FD2_HOST_FILES_H
#define FD2_HOST_FILES_H
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 返回已解析且在资源树外的 PCM 取证目录；调用方用 free 释放。 */
char *fd2_capture_directory(const char *path, const char *game_dir);
FILE *fd2_open_read(const char *path);
/* 资源读取可使用已挂载的 ZIP。调用方用 SDL_free 释放；配置和存档用 fd2_open_read。 */
void *fd2_read_asset_file(const char *path, size_t maximum, size_t *size);
typedef enum {
    FD2_REPLACE_UNSYNCED = -2, /* 目标已替换，但目录同步失败。 */
    FD2_REPLACE_FAILED = -1,   /* 目标未替换。 */
    FD2_REPLACE_OK = 0
} fd2_replace_result;
/* 在资源树外，通过同目录独占临时文件替换目标。 */
fd2_replace_result fd2_replace_file(const char *path, const void *data, size_t size, const char *game_dir);
#ifdef __cplusplus
}
#endif
#endif
