#include "launcher.h"
#include "profile.h"
#include <SDL3/SDL.h>
#include <emscripten/emscripten.h>

EMSCRIPTEN_KEEPALIVE const char *fdps_web_asset_name(unsigned index) {
    return index < FDPS_ZIP_ASSET_COUNT ? fdps_zip_assets[index] : NULL;
}

EMSCRIPTEN_KEEPALIVE int fdps_web_run(const char *save_path, int setup) {
    char *args[] = {"fdpssdl", "--config", "/fdpssdl-save/fdpssdl.cfg", NULL, NULL, NULL};
    int count = 3;
    if (setup) args[count++] = "--setup";
    args[count++] = "/original_game";
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_KEYBOARD_ELEMENT, "#canvas");
    if (!SDL_SetEnvironmentVariable(SDL_GetEnvironment(), fdps_game_profile.save_environment, save_path, true)) return 1;
    return fdps_run(count, args);
}
