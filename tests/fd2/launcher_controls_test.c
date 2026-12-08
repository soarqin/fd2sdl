/* 无窗口设备的界面操作回归，实际 WGC 窗口另由 launcher_window 验证。 */
#include "fd2/launcher.c"
#include "launcher/setup.c"
#include <assert.h>

static fd2_folder_request *picker;

void fd2_platform_open_picker(SDL_Window *window, fd2_folder_request *request, const char *directory) {
    assert(window);
    assert(directory == fd2_get_settings()->game_dir);
    picker = request;
}

static void mouse_click(setup *ui, int x, int y) {
    SDL_Event e = {0};
    e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.windowID = SDL_GetWindowID(ui->window);
    e.button.button = SDL_BUTTON_LEFT;
    e.button.x = (float)x;
    e.button.y = (float)y;
    assert(handle_event(ui, &e));
}

static void finger(setup *ui, Uint32 type, int x, int y) {
    SDL_Event event = {0};
    event.type = type;
    event.tfinger.touchID = 1;
    event.tfinger.fingerID = 2;
    event.tfinger.windowID = SDL_GetWindowID(ui->window);
    event.tfinger.x = (float)x / WIDTH;
    event.tfinger.y = (float)y / HEIGHT;
    assert(handle_event(ui, &event));
}

static void check_touch(setup *ui) {
    open_page(ui, PATHS);
    int keyboard_y = 98 + KEYBOARD * 43;
    finger(ui, SDL_EVENT_FINGER_DOWN, 40, keyboard_y);
    assert(ui->page == PATHS);
    finger(ui, SDL_EVENT_FINGER_CANCELED, 40, keyboard_y);
    finger(ui, SDL_EVENT_FINGER_UP, 40, keyboard_y);
    assert(ui->page == PATHS);
    finger(ui, SDL_EVENT_FINGER_DOWN, 40, keyboard_y);
    finger(ui, SDL_EVENT_FINGER_UP, 40, keyboard_y);
    assert(ui->page == KEYBOARD);
    finger(ui, SDL_EVENT_FINGER_DOWN, 450, 300);
    finger(ui, SDL_EVENT_FINGER_UP, 450, 180);
    assert(ui->top == 3 && !ui->capture);
    SDL_Event synthetic = {0};
    synthetic.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    synthetic.button.which = SDL_TOUCH_MOUSEID;
    synthetic.button.button = SDL_BUTTON_LEFT;
    synthetic.button.windowID = SDL_GetWindowID(ui->window);
    synthetic.button.x = 40;
    synthetic.button.y = 98;
    assert(handle_event(ui, &synthetic) && ui->page == KEYBOARD);
}

static void check_window_events(setup *ui) {
    SDL_Window *previous = SDL_CreateWindow("previous", 64, 64, SDL_WINDOW_HIDDEN);
    assert(previous);
    const SDL_WindowID old_id = SDL_GetWindowID(previous);
    SDL_DestroyWindow(previous);
    SDL_Event event = {.window = {.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED, .windowID = old_id}};
    assert(!handle_event(ui, &event) && !ui->done);
    event = (SDL_Event){.key = {.type = SDL_EVENT_KEY_DOWN, .windowID = old_id, .scancode = SDL_SCANCODE_F2}};
    const bool traditional = ui->traditional;
    assert(!handle_event(ui, &event) && ui->traditional == traditional);
    event.key.windowID = 0;
    event.key.repeat = true;
    assert(handle_event(ui, &event) && ui->traditional == traditional);
    event.key.repeat = false;
    assert(handle_event(ui, &event) && ui->traditional != traditional);
    event.key.windowID = SDL_GetWindowID(ui->window);
    assert(handle_event(ui, &event) && ui->traditional == traditional);
}

static void check_initial_language(void) {
    static const struct { const char *locale; bool simplified; } cases[] = {
        {"zh_CN", true}, {"zh_SG", true}, {"zh_Hans", true}, {"zh-Hans_CN", true},
        {"zh_TW", false}, {"zh_HK", false}, {"zh-Hant_CN", false},
        {"en_US,zh_CN", false}, {"ja_JP", false}, {"", false}
    };
    for (size_t i = 0; i < SDL_arraysize(cases); ++i) {
        assert(SDL_SetHintWithPriority(SDL_HINT_PREFERRED_LOCALES, cases[i].locale, SDL_HINT_OVERRIDE));
        assert(fd_setup_prefers_simplified_chinese() == cases[i].simplified);
    }
    SDL_ResetHint(SDL_HINT_PREFERRED_LOCALES);
}

static void check_data_pickers(setup *ui) {
    open_page(ui, PATHS);
    mouse_click(ui, 490, ROW_Y + 8);
    assert(ui->pending && ui->pending == picker && picker->kind == FD2_PICK_DIRECTORY && !ui->editing);
    fd2_folder_complete(picker, NULL, NULL);
    assert(poll_folder(ui) && !ui->pending && !strcmp(fd2_get_settings()->game_dir, "."));

    command(ui, SDL_SCANCODE_RETURN, 0);
    assert(ui->pending && ui->pending == picker && picker->kind == FD2_PICK_DIRECTORY);
    fd2_folder_complete(picker, "路径/资料", NULL);
    assert(poll_folder(ui) && !ui->available && !strcmp(fd2_get_settings()->game_dir, "路径/资料"));
    char label[96], value[FD2_PATH_SIZE];
    row_text(ui, &ui->rows[ui->index], label, value, sizeof(value));
    assert(!strcmp(value, "路径/资料"));

    command(ui, SDL_SCANCODE_DOWN, 0);
    pad_command(ui, SDL_GAMEPAD_BUTTON_SOUTH);
    assert(ui->pending && ui->pending == picker && picker->kind == FD2_PICK_ZIP && !ui->editing);
    fd2_folder_complete(picker, NULL, "Picker error");
    assert(poll_folder(ui) && !strcmp(ui->status, "Picker error"));
    assert(!strcmp(fd2_get_settings()->game_dir, "路径/资料"));
}

static void check_shader_picker(setup *ui) {
    open_page(ui, VIDEO);
    while (ui->index < ui->count && ui->rows[ui->index].kind != SHADER_FILE) ++ui->index;
    assert(ui->index + 1 < ui->count);
    assert(!*fd2_get_settings()->shader);
    activate_row(ui);
    assert(ui->pending == picker && picker->kind == FD2_PICK_SHADER);
    fd2_folder_complete(picker, "filters/sharp bilinear.glsl", NULL);
    assert(poll_folder(ui) && !strcmp(fd2_get_settings()->shader, "filters/sharp bilinear.glsl"));
    assert(fd2_settings_gameplay_is_default());
    char label[96], value[FD2_PATH_SIZE];
    row_text(ui, &ui->rows[ui->index], label, value, sizeof(value));
    assert(!strcmp(value, "sharp bilinear.glsl"));

    activate_row(ui);
    fd2_folder_complete(picker, NULL, NULL);
    assert(poll_folder(ui) && !strcmp(fd2_get_settings()->shader, "filters/sharp bilinear.glsl"));
    activate_row(ui);
    fd2_folder_complete(picker, "invalid\npath.glsl", NULL);
    assert(poll_folder(ui) && *ui->status &&
           !strcmp(fd2_get_settings()->shader, "filters/sharp bilinear.glsl"));
    ++ui->index;
    assert(ui->rows[ui->index].kind == SHADER_OFF);
    activate_row(ui);
    assert(!*fd2_get_settings()->shader);
}

int main(void) {
    assert(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO));
    check_initial_language();
    fd2_settings_defaults();
    fd2_config_file config = {0};
    const fd_setup_profile profile = fd2_setup_profile();
    setup ui = {.profile = &profile, .config = &config, .stick = -1};
    assert(SDL_CreateWindowAndRenderer("controls", WIDTH, HEIGHT, SDL_WINDOW_HIDDEN, &ui.window, &ui.renderer));
    check_window_events(&ui);
    check_touch(&ui);
    check_data_pickers(&ui);
    check_shader_picker(&ui);
    mouse_click(&ui, 40, 88 + VIDEO * 43 + 10);
    mouse_click(&ui, 755, ROW_Y + 10);
    assert(ui.page == VIDEO && fd2_get_settings()->window_scale == 4 && fd2_settings_gameplay_is_default());
    mouse_click(&ui, 710, 28);
    assert(ui.traditional && !strcmp(SDL_GetWindowTitle(ui.window), "FD2-SDL " FD2_VERSION " 啟動設定"));
    command(&ui, SDL_SCANCODE_F2, 0);
    assert(!ui.traditional && !strcmp(SDL_GetWindowTitle(ui.window), "FD2-SDL " FD2_VERSION " 启动设置"));
    mouse_click(&ui, 40, 88 + SOUND * 43 + 10);
    ui.index = ui.count - 1;
    activate_row(&ui);
    assert(ui.preview);
    stop_preview(&ui);
    mouse_click(&ui, 40, 88 + GAMEPAD * 43 + 10);
    ui.focus = ROWS;
    ui.index = 3; /* 死区、恢复、修饰之后是虚拟 Up。 */
    pad_command(&ui, SDL_GAMEPAD_BUTTON_SOUTH);
    assert(ui.capture);
    pad_command(&ui, SDL_GAMEPAD_BUTTON_NORTH);
    assert(!ui.capture && fd_pad_binding(&fd2_bindings, SDL_GAMEPAD_BUTTON_NORTH).key == SDL_SCANCODE_UP);
    pad_command(&ui, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    assert(ui.page == KEYBOARD);
    ui.index = 2;
    activate_row(&ui);
    command(&ui, SDL_SCANCODE_J, 0);
    assert(fd_keyboard_binding(&fd2_bindings, SDL_SCANCODE_J).key == SDL_SCANCODE_UP);
    command(&ui, SDL_SCANCODE_DELETE, 0);
    assert(fd_keyboard_binding(&fd2_bindings, SDL_SCANCODE_J).key == SDL_SCANCODE_J);
    perform(&ui, RESET);
    assert(fd2_get_settings()->window_scale == 3 && fd_pad_binding(&fd2_bindings, SDL_GAMEPAD_BUTTON_NORTH).key == SDL_SCANCODE_F1);
    perform(&ui, SAVE);
    assert(!ui.done && !config.path && *ui.status);
    open_page(&ui, SOUND);
    mouse_click(&ui, 490, ROW_Y + 8);
    assert(ui.editing);
    insert_text(&ui, "invalid");
    mouse_click(&ui, 300, 507);
    assert(ui.editing && !ui.done);
    mouse_click(&ui, 700, 507);
    assert(!ui.editing && ui.done && !ui.result && fd2_get_settings()->volume == 100);
    SDL_DestroyRenderer(ui.renderer);
    SDL_DestroyWindow(ui.window);
    SDL_Quit();
    return 0;
}
