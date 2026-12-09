#include "launcher.h"
#include "bindings.h"
#include "input.h"
#include "profile.h"
#include "launcher/setup.h"
#include "version.h"

bool fd2_setup_requested(const fd2_config_file *config, bool development_mode) {
#ifdef SDL_PLATFORM_EMSCRIPTEN
    (void)development_mode;
    return config->setup;
#elif defined(FD2_MOBILE)
    return config->setup || (!development_mode && config->path);
#else
    return config->setup || (!development_mode && config->path &&
                             (!config->found || fd2_get_settings()->show_on_start));
#endif
}
static void reset(void *data, bool no_config) {
    (void)data;
    (void)no_config;
    fd2_settings_defaults();
}

static bool restore(const fd_config_file *config, void *data) {
    (void)data;
    return fd2_config_restore(config);
}

static fd2_replace_result write_settings(fd_config_file *config, void *data) {
    (void)data;
    return fd2_config_write(config);
}

static bool quit_requested(void) {
    return fd2_input_host_quit_requested() != 0;
}

static fd_setup_profile fd2_setup_profile(void) {
    size_t count;
    const fd2_setting *items = fd2_settings_table(&count);
    return (fd_setup_profile){
        .game = &fd2_game_profile, .title = "FD2-SDL", .version = FD2_VERSION,
        .items = items, .count = count, .bindings = &fd2_bindings,
#ifdef FD2_FOLDER_PICKER
        .zip = true,
#endif
        .reset = reset, .restore = restore, .write = write_settings, .quit_requested = quit_requested
    };
}

int fd2_launcher_run(fd2_config_file *config, SDL_Window **game_window) {
    fd_setup_profile profile = fd2_setup_profile();
    return fd_setup_run(&profile, config, game_window);
}
