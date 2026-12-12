#include "launcher.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#if defined(SDL_PLATFORM_MACOS) || defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
#include "platform/posix/user_directory.h"
#endif

int main(int argc, char **argv) {
#ifdef SDL_PLATFORM_MACOS
    if (!fd_use_finder_directory("fdpssdl")) return 1;
#elif defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    if (!fd_use_user_directory("fdpssdl")) return 1;
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif
    return fdps_run(argc, argv);
}
