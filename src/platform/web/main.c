#include "fd2/profile.h"
#include "platform/app.h"
#include "settings.h"
#include <emscripten/emscripten.h>

EMSCRIPTEN_KEEPALIVE const char *fd2_web_asset_name(unsigned index) {
    return index < FD2_ASSET_COUNT ? fd2_asset_names[index] : NULL;
}

/* 网页检查资源并取得用户点击后才进入游戏，键盘事件绑定到游戏画布。 */
EMSCRIPTEN_KEEPALIVE int fd2_web_run(const char *save_path, int setup) {
    char *argv[] = {"fd2sdl", "--config", "/fd2sdl-save/fd2sdl.cfg", setup ? "--setup" : NULL, NULL};
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_KEYBOARD_ELEMENT, "#canvas");
    if (!SDL_SetEnvironmentVariable(SDL_GetEnvironment(), fd2_game_profile.save_environment,
                                    save_path, true)) return 1;
    return fd2_app_main(setup ? 4 : 3, argv);
}
