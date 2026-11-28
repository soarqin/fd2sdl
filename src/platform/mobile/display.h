#ifndef FD2_MOBILE_DISPLAY_H
#define FD2_MOBILE_DISPLAY_H
#include <SDL3/SDL.h>

/* SDL 在生命周期回调里立即派发前台事件。排入窗口重绘后再由 SDL 主线程呈现。 */
static bool SDLCALL fd2_mobile_foreground(void *unused, SDL_Event *event) {
    (void)unused;
    if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND) {
        SDL_Event redraw = {0};
        redraw.type = SDL_EVENT_WINDOW_EXPOSED;
        SDL_PushEvent(&redraw);
    }
    return true;
}
#endif
