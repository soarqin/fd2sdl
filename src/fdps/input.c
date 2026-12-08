#include "input.h"
#include "common/input/events.h"

void fdps_input_open(fdps_input *input, SDL_Window *window, const fdps_settings *settings) {
    *input = (fdps_input){.settings = settings, .window = SDL_GetWindowID(window), .stick = -1};
    input->gamepad_ready = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    if (input->gamepad_ready) input->pad = fd_first_gamepad(0);
}

void fdps_input_close(fdps_input *input) {
    if (input->pad) SDL_CloseGamepad(input->pad);
    input->pad = NULL;
    if (input->gamepad_ready) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    input->gamepad_ready = false;
}

static bool direction(SDL_Scancode key) {
    return key >= SDL_SCANCODE_RIGHT && key <= SDL_SCANCODE_UP;
}

static void remember_repeat(fdps_input *input, unsigned source, const SDL_Event *event) {
    if (event->type == SDL_EVENT_KEY_DOWN && direction(event->key.scancode)) {
        input->repeat_at = SDL_GetTicks() + input->settings->key_repeat_delay_ms;
        input->repeat_source = source;
        input->repeated = *event;
    } else if (event->type == SDL_EVENT_KEY_UP && source == input->repeat_source) {
        input->repeat_at = 0;
    }
}

static int pad_key(fdps_input *input, int source, bool down, SDL_Event *event) {
    const fd_binding binding = fd_pad_binding(&input->settings->bindings, source);
    if (!binding.key) return 0;
    *event = (SDL_Event){.key = {
        .type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP, .down = down,
        .windowID = input->window, .scancode = binding.key, .mod = binding.mods
    }};
    remember_repeat(input, SDL_SCANCODE_COUNT + (unsigned)source, event);
    return 1;
}

int fdps_input_translate(fdps_input *input, const SDL_Event *event, SDL_Event output[2]) {
    if (!fd_input_event_for_window(event, input->window)) return 0;
    switch (event->type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        if (!input->pad) input->pad = fd_first_gamepad(0);
        return 0;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (input->pad && SDL_GetGamepadID(input->pad) == event->gdevice.which) {
            SDL_CloseGamepad(input->pad);
            input->pad = fd_first_gamepad(event->gdevice.which);
            input->stick = -1;
            input->x = input->y = 0;
            if (input->repeat_source >= SDL_SCANCODE_COUNT) input->repeat_at = 0;
            output[0] = *event; /* 等待确认键松开的窗口也要收到拔除通知。 */
            return 1;
        }
        return 0;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (input->pad && SDL_GetGamepadID(input->pad) == event->gbutton.which)
            return pad_key(input, event->gbutton.button, event->gbutton.down, output);
        return 0;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        if (!input->pad || SDL_GetGamepadID(input->pad) != event->gaxis.which) return 0;
        if (event->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) input->x = event->gaxis.value;
        else if (event->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) input->y = event->gaxis.value;
        else return 0;
        const int next = fd_stick_direction(input->x, input->y, input->stick, input->settings->gamepad_deadzone);
        if (next == input->stick) return 0;
        int count = input->stick < 0 ? 0 : pad_key(input, input->stick, false, &output[0]);
        input->stick = next;
        if (next >= 0) count += pad_key(input, next, true, &output[count]);
        return count;
    }
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        if (event->key.repeat) return 0;
        const fd_binding binding = fd_keyboard_binding(&input->settings->bindings, event->key.scancode);
        if (!binding.key) return 0;
        *output = *event;
        output->key.scancode = binding.key;
        output->key.mod |= binding.mods;
        remember_repeat(input, (unsigned)event->key.scancode, output);
        return 1;
    }
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        input->repeat_at = 0;
        break;
    default:
        break;
    }
    *output = *event;
    return 1;
}

int fdps_input_wait_ms(const fdps_input *input, int timeout) {
    if (!input->repeat_at) return timeout;
    const Uint64 now = SDL_GetTicks();
    return input->repeat_at > now ? (int)SDL_min((Uint64)timeout, input->repeat_at - now) : 0;
}

bool fdps_input_repeat(fdps_input *input, SDL_Event *event) {
    const Uint64 now = SDL_GetTicks();
    if (!input->repeat_at || now < input->repeat_at) return false;
    *event = input->repeated;
    input->repeat_at = now + input->settings->key_repeat_rate_ms;
    return true;
}
