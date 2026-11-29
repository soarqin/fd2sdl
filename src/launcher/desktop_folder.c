#include "folder.h"

static void SDLCALL chosen(void *request, const char *const *files, int filter) {
    (void)filter;
    fd2_folder_complete(request, files ? files[0] : NULL, files ? NULL : SDL_GetError());
}

void fd2_platform_choose_data(SDL_Window *window, fd2_folder_request *request) {
    const char *current = fd2_get_settings()->game_dir;
    static const SDL_DialogFileFilter filters[] = {{"ZIP", "zip"}};
    if (request->zip)
        SDL_ShowOpenFileDialog(chosen, request, window, filters, SDL_arraysize(filters), NULL, false);
    else
        SDL_ShowOpenFolderDialog(chosen, request, window, current, false);
}
