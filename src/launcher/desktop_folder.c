#include "folder.h"

static void SDLCALL chosen(void *request, const char *const *files, int filter) {
    (void)filter;
    fd2_folder_complete(request, files ? files[0] : NULL, files ? NULL : SDL_GetError());
}

void fd2_platform_choose_folder(SDL_Window *window, fd2_folder_request *request) {
    SDL_ShowOpenFolderDialog(chosen, request, window, fd2_get_settings()->game_dir, false);
}
