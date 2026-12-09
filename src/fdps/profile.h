#ifndef FDPS_PROFILE_H
#define FDPS_PROFILE_H

#include "common/settings/options.h"
#include "common/settings/settings_text.h"

enum { FDPS_PATH_SIZE = 4096, FDPS_HDD_ASSET_COUNT = 10 };
enum { FDPS_HDD_PATH, FDPS_CD1_PATH, FDPS_CD2_PATH, FDPS_SAVE_PATH, FDPS_PATH_COUNT };

typedef struct {
    char game_dir[FDPS_PATH_SIZE], cd1_dir[FDPS_PATH_SIZE], cd2_dir[FDPS_PATH_SIZE];
    char save_path[FDPS_PATH_SIZE];
} fdps_paths;

typedef struct {
    int level_up_growth, ai_attack_high_defense, disable_rest_healing;
} fdps_rule_options;

typedef struct {
    fdps_paths paths;
    fd_bindings bindings;
    fdps_rule_options rules;
    int show_on_start, window_scale, fullscreen, scale_mode, filter, aspect_4_3;
    int volume, mute, gamepad_deadzone, key_repeat_delay_ms, key_repeat_rate_ms;
    int text_speed, animation_speed, new_game_battle_effect, new_game_info_board;
    char shader[FDPS_PATH_SIZE], renderer[128], device[512];
} fdps_settings;

enum { FDPS_SETTING_CAPACITY = 32 };
size_t fdps_settings_table(fdps_settings *settings, fd_setting items[FDPS_SETTING_CAPACITY]);
bool fdps_settings_read(fdps_settings *settings, const char *source);
fd2_replace_result fdps_settings_write(fd_config_file *file, fdps_settings *settings);
bool fdps_settings_gameplay_is_default(fdps_settings *settings);

extern const fd_game_profile fdps_game_profile;
enum { FDPS_ZIP_ASSET_COUNT = FDPS_HDD_ASSET_COUNT + 1 + 2 * 7 + 36 };
extern const char *const fdps_zip_assets[FDPS_ZIP_ASSET_COUNT];
extern const char *const fdps_hdd_assets[FDPS_HDD_ASSET_COUNT];

bool fdps_paths_read(fdps_paths *paths, const char *source);
bool fdps_paths_set_directory(fdps_paths *paths, int directory, const char *value);
const char *fdps_save_path(const fdps_paths *paths);

#endif
