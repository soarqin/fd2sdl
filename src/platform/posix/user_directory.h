#ifndef FD2_USER_DIRECTORY_H
#define FD2_USER_DIRECTORY_H
#include <SDL3/SDL.h>
#include <unistd.h>

/* 相对资源名随应用容器迁移，配置与存档都落在可写的应用目录。 */
static inline bool fd_use_user_directory(const char *app) {
    char *path = SDL_GetPrefPath(app, app);
    bool ok = path && chdir(path) == 0;
    if (!ok) SDL_Log("Cannot enter preferences directory: %s", path ? path : SDL_GetError());
    SDL_free(path);
    return ok;
}

#if defined(SDL_PLATFORM_MACOS)
/* Finder 从根目录启动。终端及便携配置仍使用原工作目录。 */
static inline bool fd_use_finder_directory(const char *app) {
    char *cwd = SDL_GetCurrentDirectory();
    bool finder = cwd && !SDL_strcmp(cwd, "/");
    SDL_free(cwd);
    return !finder || fd_use_user_directory(app);
}
#endif
#endif
