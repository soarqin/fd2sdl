#ifndef FD2_USER_DIRECTORY_H
#define FD2_USER_DIRECTORY_H
#include <SDL3/SDL.h>
#include <unistd.h>

/* 相对资源名随应用容器迁移，配置与存档都落在可写的应用目录。 */
static inline bool fd2_use_user_directory(void) {
    char *path = SDL_GetPrefPath("fd2sdl", "fd2sdl");
    bool ok = path && chdir(path) == 0;
    if (!ok) SDL_Log("Cannot enter preferences directory: %s", path ? path : SDL_GetError());
    SDL_free(path);
    return ok;
}
#endif
