#ifndef FD2_GAME_ZIP_H
#define FD2_GAME_ZIP_H
#include <stdbool.h>
#include <stddef.h>

enum { FD2_GAME_ZIP_MAX_BYTES = 128 * 1024 * 1024 };

bool fd2_asset_source_is_file(const char *path);
/* 每次重读并校验。设置页只检查，启动时才保留整套资源；失败时保留原挂载。 */
bool fd2_zip_load(const char *path, bool mount);
/* names 为大写 ASCII 文件名，成功挂载后须保留至卸载或替换。 */
bool fd2_zip_load_assets(const char *path, bool mount, const char *const *names, int count);
void fd2_zip_unmount(void);
const void *fd2_zip_asset(const char *path, size_t *size);
#endif
