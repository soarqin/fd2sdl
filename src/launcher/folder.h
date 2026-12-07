#ifndef FD2_LAUNCHER_FOLDER_H
#define FD2_LAUNCHER_FOLDER_H
#include <SDL3/SDL.h>

enum { FD_FOLDER_PATH_SIZE = 4096 };

typedef enum { FD2_PICK_DIRECTORY, FD2_PICK_ZIP, FD2_PICK_SHADER } fd2_picker_kind;

typedef struct {
    SDL_AtomicInt references, done;
    char path[FD_FOLDER_PATH_SIZE], error[256];
    char staging[32];
    fd2_picker_kind kind;
} fd2_folder_request;

/* 窗口与系统回调各持有一次引用，回调可晚于窗口关闭。 */
fd2_folder_request *fd2_folder_open(SDL_Window *window, fd2_picker_kind kind, const char *directory);
void fd2_folder_release(fd2_folder_request *request);
void fd2_folder_complete(fd2_folder_request *request, const char *path, const char *error);
void fd2_platform_open_picker(SDL_Window *window, fd2_folder_request *request, const char *directory);
#endif
