#include "fdps/input.h"
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FDPS input:%d: %s (%s)\n", __LINE__, #expr, SDL_GetError()); \
    goto done; \
} } while (0)

int main(void) {
    int status = 1;
    SDL_Window *window = NULL;
    fdps_input input = {0};
    SDL_JoystickID pad = 0;
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1209/0xfd01");
    CHECK(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD));
    window = SDL_CreateWindow("FDPS input test", 320, 200, SDL_WINDOW_HIDDEN);
    CHECK(window);

    fdps_settings settings;
    CHECK(fdps_settings_read(&settings, "[input]\ngamepad_deadzone = 60\n"
                              "[keyboard]\nCtrl+Down = J\n[gamepad]\nstick_right = Up\n"
                              "[pacing]\nkey_repeat_delay_ms = 650\nkey_repeat_rate_ms = 80\n"));
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id = 0x1209;
    desc.product_id = 0xfd01;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "FDPS test controller";
    pad = SDL_AttachVirtualJoystick(&desc);
    CHECK(pad);
    fdps_input_open(&input, window, &settings);
    CHECK(input.pad && SDL_GetGamepadID(input.pad) == pad);

    SDL_Event mapped[2];
    /* 点按、滑动与长按在松指时各生成一对事件，不进入方向键连发。 */
    input.touch_keys = true;
    const struct { float dx, dy; unsigned duration; SDL_Scancode key; } gestures[] = {
        {0.01f, 0.01f, 80, SDL_SCANCODE_RETURN}, {0, 0, 600, SDL_SCANCODE_ESCAPE},
        {-0.2f, 0.03f, 700, SDL_SCANCODE_LEFT}, {0.2f, 0, 90, SDL_SCANCODE_RIGHT},
        {0.01f, -0.2f, 100, SDL_SCANCODE_UP}, {0, 0.2f, 100, SDL_SCANCODE_DOWN}
    };
    for (size_t i = 0; i < SDL_arraysize(gestures); ++i) {
        SDL_Event touch = {.tfinger = {.type = SDL_EVENT_FINGER_DOWN, .timestamp = 1000, .windowID = input.window,
                                      .touchID = 1, .fingerID = 2, .x = 0.5f, .y = 0.5f}};
        CHECK(fdps_input_translate(&input, &touch, mapped) == 0);
        touch.tfinger.type = SDL_EVENT_FINGER_UP;
        touch.tfinger.x += gestures[i].dx;
        touch.tfinger.y += gestures[i].dy;
        touch.tfinger.timestamp += SDL_MS_TO_NS(gestures[i].duration);
        touch.tfinger.fingerID = 3;
        CHECK(fdps_input_translate(&input, &touch, mapped) == 0 && input.touching);
        touch.tfinger.fingerID = 2;
        CHECK(fdps_input_translate(&input, &touch, mapped) == 2 && !input.touching && !input.repeat_at);
        CHECK(mapped[0].key.type == SDL_EVENT_KEY_DOWN && mapped[0].key.down &&
              mapped[1].key.type == SDL_EVENT_KEY_UP && !mapped[1].key.down &&
              mapped[0].key.scancode == gestures[i].key && mapped[1].key.scancode == gestures[i].key);
    }
    SDL_Event touch = {.tfinger = {.type = SDL_EVENT_FINGER_DOWN, .timestamp = 1000, .windowID = input.window,
                                   .touchID = 1, .fingerID = 4, .x = 0.5f, .y = 0.5f}};
    CHECK(fdps_input_translate(&input, &touch, mapped) == 0);
    touch.tfinger.type = SDL_EVENT_FINGER_UP;
    touch.tfinger.timestamp = 500;
    CHECK(fdps_input_translate(&input, &touch, mapped) == 2 && !input.touching &&
          mapped[0].key.scancode == SDL_SCANCODE_RETURN && mapped[1].key.scancode == SDL_SCANCODE_RETURN);
    touch = (SDL_Event){.tfinger = {.type = SDL_EVENT_FINGER_DOWN, .windowID = input.window, .touchID = 1}};
    CHECK(fdps_input_translate(&input, &touch, mapped) == 0);
    touch.tfinger.type = SDL_EVENT_FINGER_CANCELED;
    CHECK(fdps_input_translate(&input, &touch, mapped) == 0 && !input.touching);
    touch.tfinger.type = SDL_EVENT_FINGER_UP;
    CHECK(fdps_input_translate(&input, &touch, mapped) == 0);
    SDL_Event click = {.button = {.type = SDL_EVENT_MOUSE_BUTTON_DOWN, .windowID = input.window,
                                  .which = SDL_TOUCH_MOUSEID, .button = SDL_BUTTON_LEFT}};
    CHECK(fdps_input_translate(&input, &click, mapped) == 0);
    input.touch_keys = false;
    CHECK(fdps_input_translate(&input, &click, mapped) == 1 && mapped[0].type == SDL_EVENT_MOUSE_BUTTON_DOWN);

    SDL_Event event = {.key = {.type = SDL_EVENT_KEY_DOWN, .windowID = input.window, .scancode = SDL_SCANCODE_J}};
    CHECK(fdps_input_translate(&input, &event, mapped) == 1 && mapped[0].key.scancode == SDL_SCANCODE_DOWN &&
          (mapped[0].key.mod & SDL_KMOD_CTRL) && input.repeat_at);
    CHECK(fdps_input_wait_ms(&input, 1000) <= 650 && fdps_input_wait_ms(&input, 1000) > 0);
    event.key.repeat = true;
    CHECK(fdps_input_translate(&input, &event, mapped) == 0);
    SDL_Delay(1);
    input.repeat_at = SDL_GetTicks();
    CHECK(fdps_input_repeat(&input, mapped) && mapped[0].key.scancode == SDL_SCANCODE_DOWN &&
          fdps_input_wait_ms(&input, 1000) <= 80);
    event.key.type = SDL_EVENT_KEY_UP;
    event.key.repeat = false;
    CHECK(fdps_input_translate(&input, &event, mapped) == 1 && !input.repeat_at);

    /* 未知或越界物理键不得向游戏透传 scancode=0 事件。 */
    event = (SDL_Event){.key = {.type = SDL_EVENT_KEY_DOWN, .windowID = input.window, .scancode = SDL_SCANCODE_UNKNOWN}};
    CHECK(fdps_input_translate(&input, &event, mapped) == 0);

    event = (SDL_Event){.gaxis = {.type = SDL_EVENT_GAMEPAD_AXIS_MOTION, .which = pad,
                                 .axis = SDL_GAMEPAD_AXIS_LEFTX, .value = 16500}};
    CHECK(fdps_input_translate(&input, &event, mapped) == 0);
    event.gaxis.value = 22000;
    CHECK(fdps_input_translate(&input, &event, mapped) == 1 && mapped[0].key.scancode == SDL_SCANCODE_UP &&
          mapped[0].key.down && input.repeat_at);
    event.gaxis.value = -22000;
    CHECK(fdps_input_translate(&input, &event, mapped) == 2 && mapped[0].key.scancode == SDL_SCANCODE_UP &&
          !mapped[0].key.down && mapped[1].key.scancode == SDL_SCANCODE_LEFT && mapped[1].key.down);
    event.gaxis.value = 0;
    CHECK(fdps_input_translate(&input, &event, mapped) == 1 && mapped[0].type == SDL_EVENT_KEY_UP && !input.repeat_at);
    event = (SDL_Event){.key = {.type = SDL_EVENT_KEY_DOWN, .windowID = input.window, .scancode = SDL_SCANCODE_J}};
    CHECK(fdps_input_translate(&input, &event, mapped) == 1 && input.repeat_at);
    const Uint64 keyboard_repeat = input.repeat_at;
    CHECK(SDL_DetachVirtualJoystick(pad));
    event = (SDL_Event){.gdevice = {.type = SDL_EVENT_GAMEPAD_REMOVED, .which = pad}};
    pad = 0;
    CHECK(fdps_input_translate(&input, &event, mapped) == 1 && mapped[0].type == SDL_EVENT_GAMEPAD_REMOVED &&
          input.repeat_at == keyboard_repeat);
    status = 0;
done:
    fdps_input_close(&input);
    if (pad) SDL_DetachVirtualJoystick(pad);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return status;
}
