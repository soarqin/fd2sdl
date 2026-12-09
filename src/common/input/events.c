#include "events.h"

bool fd_input_event_for_window(const SDL_Event *event, SDL_WindowID window) {
    /* 移动端恢复 Surface 时由宿主发送无窗口 ID 的重绘通知。 */
    if (event->type == SDL_EVENT_WINDOW_EXPOSED && !event->window.windowID) return true;
    if (event->type >= SDL_EVENT_WINDOW_FIRST && event->type <= SDL_EVENT_WINDOW_LAST)
        return event->window.windowID == window;

    SDL_WindowID source;
    switch (event->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        source = event->key.windowID;
        break;
    case SDL_EVENT_TEXT_INPUT:
        source = event->text.windowID;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        return event->button.windowID == window;
    case SDL_EVENT_MOUSE_WHEEL:
        return event->wheel.windowID == window;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        source = event->tfinger.windowID;
        break;
    case SDL_EVENT_RENDER_TARGETS_RESET:
    case SDL_EVENT_RENDER_DEVICE_RESET:
        source = event->render.windowID;
        break;
    default:
        return true;
    }
    return !source || source == window;
}

bool fd_input_key_pressed(const SDL_Event *event) {
    return event->type == SDL_EVENT_KEY_DOWN && !event->key.repeat;
}

bool fd_input_window_close(const SDL_Event *event) {
    return event->type == SDL_EVENT_QUIT || event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED;
}

bool fd_input_window_redraw(const SDL_Event *event) {
    switch (event->type) {
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_RENDER_TARGETS_RESET:
        return true;
    default:
        return false;
    }
}
