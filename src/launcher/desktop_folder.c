#include "folder.h"

static void SDLCALL chosen(void *request, const char *const *files, int filter) {
    (void)filter;
    fd2_folder_complete(request, files ? files[0] : NULL, files ? NULL : SDL_GetError());
}

void fd2_platform_choose_data(SDL_Window *window, fd2_folder_request *request) {
    static const SDL_DialogFileFilter filters[] = {{"ZIP", "zip"}};
    if (request->zip) {
        SDL_ShowOpenFileDialog(chosen, request, window, filters, SDL_arraysize(filters), NULL, false);
    } else {
        const char *current = fd2_get_settings()->game_dir;
        SDL_PathInfo info;
        const char *directory = SDL_GetPathInfo(current, &info) && info.type == SDL_PATHTYPE_DIRECTORY
            ? current : NULL;
        SDL_ShowOpenFolderDialog(chosen, request, window, directory, false);
    }
}
