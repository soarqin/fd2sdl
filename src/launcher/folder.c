#include "folder.h"
#ifdef FD2_MOBILE
#include "platform/mobile/imports.h"
#endif
#include <string.h>

void fd2_folder_release(fd2_folder_request *request) {
    if (!request || !SDL_AtomicDecRef(&request->references)) return;
#ifdef FD2_MOBILE
    if (request->staging[0]) fd2_discard_import(request->staging);
#endif
    SDL_free(request);
}

void fd2_folder_complete(fd2_folder_request *request, const char *path, const char *error) {
    if (path && (strlen(path) >= sizeof(request->path) || strpbrk(path, "\r\n")))
        error = "Invalid resource path";
    if (error) SDL_strlcpy(request->error, error, sizeof(request->error));
    else if (path) SDL_strlcpy(request->path, path, sizeof(request->path));
    SDL_SetAtomicInt(&request->done, 1);
    fd2_folder_release(request);
}

fd2_folder_request *fd2_folder_open(SDL_Window *window, bool zip) {
    fd2_folder_request *request = SDL_calloc(1, sizeof(*request));
    if (!request) return NULL;
    SDL_SetAtomicInt(&request->references, 2);
    request->zip = zip;
#ifdef FD2_MOBILE
    if (!fd2_create_import(request->staging, sizeof(request->staging), zip)) {
        fd2_folder_complete(request, NULL, "Cannot create import directory");
        return request;
    }
#endif
    fd2_platform_choose_data(window, request);
    return request;
}
