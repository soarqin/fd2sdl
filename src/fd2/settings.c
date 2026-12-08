/* 宿主设置。等级、默认值、范围和界面共用同一张表；存档选项仍归游戏。 */
#include "settings.h"
#include "fd2/bindings.h"
#include "fd2/profile.h"
#include "common/settings/options.h"
#include "common/settings/settings_text.h"
#ifndef SDL_PLATFORM_EMSCRIPTEN
#include "common/fs/game_zip.h"
#endif
#include <string.h>

static fd2_settings current;
static bool initialized;

#ifndef SDL_PLATFORM_EMSCRIPTEN
bool fd2_zip_load(const char *path, bool mount) {
    if (!path || !*path || strlen(path) >= FD2_PATH_SIZE) return SDL_SetError("Invalid ZIP path");
    return fd2_zip_load_assets(path, mount, fd2_game_profile.required_assets, fd2_game_profile.required_asset_count);
}
#endif

fd2_replace_result fd2_replace_file(const char *path, const void *data, size_t size, const char *game_dir) {
    const fd2_output_policy policy = fd_game_output_policy(&fd2_game_profile, game_dir, NULL, 0);
    return fd2_replace_file_with_policy(path, data, size, &policy);
}

#define INT(group, name, def, lo, hi, choices, grade, simplified, traditional) \
    {group, #name, simplified, traditional, grade, lo, hi, choices, def, &current.name, 0}
#define STR(group, name, def, simplified, traditional) \
    {group, #name, simplified, traditional, 'H', 0, 0, NULL, def, current.name, sizeof(current.name)}
static const fd2_setting items[] = {
    STR("paths", game_dir, ".", "游戏数据路径", "遊戲資料路徑"),
    STR("paths", save_path, fd2_save_filename, "存档路径", "存檔路徑"),
    FD_LAUNCHER_OPTIONS,
    FD_VIDEO_OPTIONS("3", "integer"),
    FD_AUDIO_INPUT_OPTIONS,
    FD_GROWTH_OPTION,
    INT("rules", rodman_recruitment, "without_mitty", FD2_RODMAN_WITHOUT_MITTY, FD2_RODMAN_ALWAYS,
        "without_mitty|always", 'R', "第 23 章罗德曼加入", "第 23 章羅德曼加入"),
    INT("rules", fix_level_30_experience, "on", 0, 1, "off|on", 'R',
        "修正 30 级经验归零", "修正 30 級經驗歸零"),
    FD_BATTLE_RULE_OPTIONS,
    INT("rules", fix_kaylas_promotion, "on", 0, 1, "off|on", 'R', "修正凯拉斯转职", "修正凱拉斯轉職"),
    FD_PACING_OPTIONS,
};
#undef INT
#undef STR

const fd2_setting *fd2_settings_table(size_t *count) {
    fd2_get_settings();
    *count = SDL_arraysize(items);
    return items;
}

static const char *default_value(const fd2_setting *item) {
    if (item->value != current.game_dir || !SDL_GetPathInfo("original_game/FDOTHER.DAT", NULL))
        return item->initial;
    /* 当前目录只要有游戏文件，就从这里检查整套资源，不跨目录拼接。 */
    for (size_t i = 0; i < FD2_ASSET_COUNT; ++i)
        if (SDL_GetPathInfo(fd2_asset_names[i], NULL)) return item->initial;
    return "original_game";
}

bool fd2_setting_set(const fd2_setting *item, const char *value) {
    if (fd_setting_assign(item, value)) return true;
    const char *fallback = default_value(item);
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[%s] %s: invalid value, using '%s'",
                item->section, item->key, fallback);
    fd_setting_assign(item, fallback);
    return false;
}

const char *fd2_setting_text(const fd2_setting *item, char number[32]) {
    return fd_setting_text(item, number);
}

void fd2_settings_defaults(void) {
    fd_settings_defaults(items, SDL_arraysize(items), &fd2_bindings, default_value);
    initialized = true;
}
const fd2_settings *fd2_get_settings(void) {
    if (!initialized) fd2_settings_defaults();
    return &current;
}
bool fd2_settings_gameplay_is_default(void) {
    fd2_get_settings();
    return fd_settings_gameplay_is_default(items, SDL_arraysize(items));
}
const char *fd2_save_path(void) {
    const char *override = fd_game_save_override(&fd2_game_profile);
    return override ? override : fd2_get_settings()->save_path;
}

int fd2_check_asset_directory(const char *directory, const char **missing) {
    return (int)fd_game_probe_assets(&fd2_game_profile, directory, NULL, missing);
}

static bool set_path(char target[FD2_PATH_SIZE], const char *path) {
    if (strlen(path) >= FD2_PATH_SIZE || strpbrk(path, "\r\n"))
        return false;
    SDL_strlcpy(target, path, FD2_PATH_SIZE);
    return true;
}

bool fd2_set_game_directory(const char *directory) {
    return *directory && set_path(current.game_dir, directory);
}

bool fd2_set_shader_path(const char *path) {
    return set_path(current.shader, path);
}

const char *fd2_asset_path(fd2_asset asset) {
    /* 同一调用可借用两个路径（例如音乐和音色库），各资源保留独立缓冲。 */
    static char paths[FD2_ASSET_COUNT][FD2_PATH_SIZE + 32];
    snprintf(paths[asset], sizeof(paths[asset]), "%s/%s", fd2_get_settings()->game_dir,
             fd2_asset_names[asset]);
    return paths[asset];
}

bool fd2_config_restore(const fd2_config_file *file) {
    if (file->source && !file->unreadable) {
        if (!fd_settings_process(file->source, NULL, items, SDL_arraysize(items), &fd2_bindings, default_value))
            return false;
        initialized = true;
        return true;
    }
    fd2_settings_defaults();
    return true;
}

bool fd2_config_open(fd2_config_file *file, int *argc, char **argv) {
    if (!fd_config_file_open(file, &fd2_game_profile, argc, argv)) return false;
    if (file->unreadable)
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Cannot read configuration %s; using defaults", file->path);
    return fd2_config_restore(file);
}

static bool serialize_settings(const char *source, SDL_IOStream *out, void *unused) {
    (void)unused;
    return fd_settings_process(source, out, items, SDL_arraysize(items), &fd2_bindings, default_value);
}

fd2_replace_result fd2_config_write(fd2_config_file *file) {
    const fd2_output_policy policy = fd_game_output_policy(&fd2_game_profile, current.game_dir, NULL, 0);
    return fd_config_file_write(file, serialize_settings, NULL, &policy);
}

void fd2_config_close(fd2_config_file *file) {
    fd_config_file_close(file);
}
