#ifndef FD_INPUT_EVENTS_H
#define FD_INPUT_EVENTS_H

#include <SDL3/SDL.h>

/* 进程级事件和未指定窗口的键盘事件仍可交给当前窗口。 */
bool fd_input_event_for_window(const SDL_Event *event, SDL_WindowID window);
bool fd_input_key_pressed(const SDL_Event *event);
bool fd_input_window_close(const SDL_Event *event);
bool fd_input_window_redraw(const SDL_Event *event);

#endif
