#ifndef FD2_MOBILE_IMPORTS_H
#define FD2_MOBILE_IMPORTS_H

/* 仅处理应用自己在 imports 下建立的资源目录。 */
void fd2_discard_import(const char *path);
void fd2_clean_old_imports(const char *current);
#endif
