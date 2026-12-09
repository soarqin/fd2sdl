#include "common/input/bindings.h"
#include "common/input/events.h"
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "host_input:%d: %s\n", __LINE__, #expr); return false; \
} } while (0)

static bool check_window_events(void) {
    const SDL_WindowID window = 3;
    const SDL_WindowID previous = 2;
    SDL_Event event = {.key = {.type = SDL_EVENT_KEY_DOWN, .windowID = window,
                              .scancode = SDL_SCANCODE_RETURN}};
    CHECK(fd_input_event_for_window(&event, window) && fd_input_key_pressed(&event));
    event.key.repeat = true;
    CHECK(!fd_input_key_pressed(&event));
    event.key.windowID = previous;
    CHECK(!fd_input_event_for_window(&event, window));
    event.key.windowID = 0;
    event.key.type = SDL_EVENT_KEY_UP;
    CHECK(fd_input_event_for_window(&event, window) && !fd_input_key_pressed(&event));

    event = (SDL_Event){.button = {.type = SDL_EVENT_MOUSE_BUTTON_DOWN, .windowID = previous}};
    CHECK(!fd_input_event_for_window(&event, window));
    event.button.windowID = window;
    CHECK(fd_input_event_for_window(&event, window));
    event = (SDL_Event){.window = {.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED, .windowID = previous}};
    CHECK(fd_input_window_close(&event) && !fd_input_event_for_window(&event, window));
    event.window.windowID = 0;
    CHECK(!fd_input_event_for_window(&event, window));
    event.window.type = SDL_EVENT_WINDOW_EXPOSED;
    CHECK(fd_input_event_for_window(&event, window) && fd_input_window_redraw(&event));
    event.window.windowID = previous;
    CHECK(!fd_input_event_for_window(&event, window));
    event = (SDL_Event){.type = SDL_EVENT_QUIT};
    CHECK(fd_input_window_close(&event) && fd_input_event_for_window(&event, window));

    event = (SDL_Event){.window = {.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, .windowID = window}};
    CHECK(fd_input_window_redraw(&event) && fd_input_event_for_window(&event, window));
    event = (SDL_Event){.render = {.type = SDL_EVENT_RENDER_TARGETS_RESET, .windowID = previous}};
    CHECK(fd_input_window_redraw(&event) && !fd_input_event_for_window(&event, window));
    event.render.windowID = window;
    CHECK(fd_input_event_for_window(&event, window));
    return true;
}

static bool check_binding_profiles(void) {
    const fd_virtual_key first_targets[] = {{"Accept", SDL_SCANCODE_RETURN}};
    const fd_virtual_key second_targets[] = {{"Apply", SDL_SCANCODE_F5}};
    const SDL_Scancode first_pad[FD_PAD_SOURCES] = {[SDL_GAMEPAD_BUTTON_SOUTH] = SDL_SCANCODE_RETURN};
    const SDL_Scancode second_pad[FD_PAD_SOURCES] = {[SDL_GAMEPAD_BUTTON_SOUTH] = SDL_SCANCODE_F5};
    const fd_binding_profile first_profile = {first_targets, SDL_arraysize(first_targets), first_pad};
    const fd_binding_profile second_profile = {second_targets, SDL_arraysize(second_targets), second_pad};
    fd_bindings first = {.profile = &first_profile}, second = {.profile = &second_profile};
    char label[64], serialized[2048] = {0};
    const int confirm = SDL_GAMEPAD_BUTTON_SOUTH;
    fd_pad_defaults(&first);
    fd_pad_defaults(&second);
    CHECK(fd_pad_binding(&first, confirm).key == SDL_SCANCODE_RETURN);
    CHECK(fd_pad_binding(&second, confirm).key == SDL_SCANCODE_F5);

    const fd_binding target = fd_binding_parse(&first, "ctrl+Accept");
    CHECK(target.key == SDL_SCANCODE_RETURN && target.mods == SDL_KMOD_LCTRL);
    fd_binding_name(&first, target, label);
    CHECK(!strcmp(label, "Ctrl+Accept") && !fd_binding_parse(&second, label).key);
    char sources[] = "J, Keypad Enter";
    fd_keyboard_read(&first, target, sources);
    CHECK(fd_keyboard_binding(&first, SDL_SCANCODE_J).key == SDL_SCANCODE_RETURN);
    CHECK(fd_keyboard_binding(&first, SDL_SCANCODE_KP_ENTER).mods == SDL_KMOD_LCTRL);
    CHECK(fd_keyboard_binding(&second, SDL_SCANCODE_J).key == SDL_SCANCODE_J);
    CHECK(!fd_keyboard_bind(&first, SDL_SCANCODE_J, (fd_binding){SDL_SCANCODE_COUNT, 0}));
    CHECK(fd_keyboard_binding(&first, SDL_SCANCODE_J).key == SDL_SCANCODE_RETURN);
    CHECK(!fd_keyboard_binding(&first, SDL_SCANCODE_COUNT).key);

    fd_pad_read(&second, confirm, "none");
    CHECK(!fd_pad_binding(&second, confirm).key && fd_pad_binding(&first, confirm).key);
    fd_pad_read(&second, confirm, "Accept");
    CHECK(fd_pad_binding(&second, confirm).key == SDL_SCANCODE_F5);
    fd_pad_bind(&second, -1, target);
    CHECK(!fd_pad_binding(&second, -1).key);

    SDL_IOStream *output = SDL_IOFromMem(serialized, sizeof(serialized) - 1);
    CHECK(output);
    bool written = fd_keyboard_write(&second, output) && fd_pad_write(&second, output);
    bool closed = SDL_CloseIO(output);
    CHECK(written && closed);
    const char *button_name = SDL_GetGamepadStringForButton(SDL_GAMEPAD_BUTTON_SOUTH);
    CHECK(button_name && fd_pad_source(button_name) == confirm);
    SDL_snprintf(label, sizeof(label), "%s = Apply\n", button_name);
    CHECK(strstr(serialized, "Apply =") && strstr(serialized, label));
    CHECK(!strstr(serialized, "Accept"));
    fd_keyboard_defaults(&first);
    CHECK(fd_keyboard_binding(&first, SDL_SCANCODE_J).key == SDL_SCANCODE_J);
    return true;
}

int main(void) {
    if (!check_window_events() || !check_binding_profiles()) return 1;
    puts("host_input: window routing, first presses and independent binding profiles passed");
    return 0;
}
