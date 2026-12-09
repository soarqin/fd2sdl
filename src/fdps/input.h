#ifndef FDPS_INPUT_H
#define FDPS_INPUT_H
#include "profile.h"

typedef struct {
    const fdps_settings *settings;
    SDL_WindowID window;
    SDL_Gamepad *pad;
    bool gamepad_ready;
    int x, y, stick;
    unsigned repeat_source;
    SDL_Event repeated;
    Uint64 repeat_at;
    bool touch_keys, touching;
    SDL_TouchID touch;
    SDL_FingerID finger;
    float start_x, start_y;
    Uint64 touch_started;
} fdps_input;

void fdps_input_open(fdps_input *input, SDL_Window *window, const fdps_settings *settings);
void fdps_input_close(fdps_input *input);
/* 摇杆从一个方向切到另一个方向时，先松开原方向。 */
int fdps_input_translate(fdps_input *input, const SDL_Event *event, SDL_Event output[2]);
int fdps_input_wait_ms(const fdps_input *input, int timeout);
bool fdps_input_repeat(fdps_input *input, SDL_Event *event);
#endif
