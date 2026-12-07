#ifndef FD2_HOST_FILES_H
#define FD2_HOST_FILES_H
#include <stdio.h>
#include <stddef.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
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
typedef struct {
    const char *game_dir;
    const char *const *asset_names;
    size_t asset_count;
    const char *const *read_only_roots;
    size_t read_only_count;
} fd2_output_policy;
/* 补充只读根保护解析后的目录和已存在目标。资源名保护工作目录内的已知文件。
 * 返回的 PCM 取证目录由调用方用 free 释放。 */
char *fd2_capture_directory_with_policy(const char *path, const fd2_output_policy *policy);
bool fd2_can_replace_file_with_policy(const char *path, const fd2_output_policy *policy);
fd2_replace_result fd2_replace_file_with_policy(const char *path, const void *data,
                                                size_t size, const fd2_output_policy *policy);
#ifdef __cplusplus
}
#endif
#endif
