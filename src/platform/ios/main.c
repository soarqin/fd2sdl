#include "platform/app.h"
#include "platform/posix/user_directory.h"
#include <SDL3/SDL_main.h>

int main(int argc, char **argv) {
    if (!fd_use_user_directory("fd2sdl")) return 1;
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    return fd2_app_main(argc, argv);
}
