#include "platform/app.h"
#include <jni.h>
#include "platform/posix/user_directory.h"
#include <SDL3/SDL_main.h>

int main(int argc, char **argv) {
    if (!fd_use_user_directory("fd2sdl")) return 1;
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    return fd2_app_main(argc, argv);
}

JNIEXPORT void JNICALL Java_org_fd2sdl_game_GameActivity_requestRedraw(JNIEnv *env, jclass type) {
    (void)env;
    (void)type;
    if (!SDL_WasInit(SDL_INIT_VIDEO)) return;
    SDL_Event event = {0};
    event.type = SDL_EVENT_WINDOW_EXPOSED;
    SDL_PushEvent(&event);
}
