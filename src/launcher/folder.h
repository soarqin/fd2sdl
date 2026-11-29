#ifndef FD2_LAUNCHER_FOLDER_H
#define FD2_LAUNCHER_FOLDER_H
#include "settings.h"

typedef struct {
    SDL_AtomicInt references, done;
    char path[FD2_PATH_SIZE], error[256];
    char staging[32];
    bool zip;
} fd2_folder_request;

/* 窗口与系统回调各持有一次引用，回调可晚于窗口关闭。 */
fd2_folder_request *fd2_folder_open(SDL_Window *window, bool zip);
void fd2_folder_release(fd2_folder_request *request);
void fd2_folder_complete(fd2_folder_request *request, const char *path, const char *error);
void fd2_platform_choose_data(SDL_Window *window, fd2_folder_request *request);
#endif
