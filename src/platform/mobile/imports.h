#ifndef FD2_MOBILE_IMPORTS_H
#define FD2_MOBILE_IMPORTS_H
#include <stdbool.h>
#include <stddef.h>

#define FD2_IMPORT_ZIP "game.zip"

/* 仅处理应用自己在 imports 下建立的资源目录。 */
bool fd2_create_import(char *path, size_t size, bool zip);
void fd2_discard_import(const char *path);
void fd2_clean_old_imports(const char *current);
#endif
