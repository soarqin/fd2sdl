/* 宿主设置。等级、默认值、范围和界面共用同一张表；存档选项仍归游戏。 */
#include "settings.h"
#include "fd2/bindings.h"
#include "fd2/profile.h"
#include "common/settings/ini.h"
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
    INT("launcher", show_on_start, "off", 0, 1, "off|on", 'H', "每次启动时显示设置", "每次啟動時顯示設定"),
    INT("video", window_scale, "3", 1, 8, NULL, 'H', "窗口倍数", "視窗倍數"),
    INT("video", fullscreen, "off", 0, 1, "off|desktop", 'H', "桌面全屏", "桌面全螢幕"),
    INT("video", scale_mode, "integer", 0, 2, "integer|letterbox|stretch", 'H', "缩放模式", "縮放模式"),
    INT("video", filter, "auto", FD2_FILTER_NEAREST, FD2_FILTER_AUTO, "nearest|linear|auto", 'H',
        "像素滤镜", "像素濾鏡"),
    INT("video", aspect_4_3, "off", 0, 1, "off|on", 'H', "校正到 4:3", "校正為 4:3"),
    STR("video", shader, "", "GLSL 滤镜", "GLSL 濾鏡"),
    STR("video", renderer, "", "渲染驱动", "繪圖驅動"),
    INT("audio", volume, "100", 0, 100, NULL, 'H', "主音量", "主音量"),
    INT("audio", mute, "off", 0, 1, "off|on", 'H', "静音", "靜音"),
    STR("audio", device, "", "输出设备", "輸出裝置"),
    INT("input", gamepad_deadzone, "50", 0, 99, NULL, 'H', "左摇杆死区 (%)", "左搖桿死區 (%)"),
    INT("rules", level_up_growth, "random", FD2_GROWTH_RANDOM, FD2_GROWTH_MIN,
        "random|max|max_minus_one|min", 'R', "升级属性成长", "升級屬性成長"),
    INT("rules", rodman_recruitment, "without_mitty", FD2_RODMAN_WITHOUT_MITTY, FD2_RODMAN_ALWAYS,
        "without_mitty|always", 'R', "第 23 章罗德曼加入", "第 23 章羅德曼加入"),
    INT("rules", fix_level_30_experience, "on", 0, 1, "off|on", 'R',
        "修正 30 级经验归零", "修正 30 級經驗歸零"),
    INT("rules", ai_attack_high_defense, "off", 0, 1, "off|on", 'R',
        "AI 攻击高防御目标", "AI 攻擊高防禦目標"),
    INT("rules", disable_rest_healing, "off", 0, 1, "off|on", 'R', "休息不回血", "休息不回血"),
    INT("rules", fix_kaylas_promotion, "on", 0, 1, "off|on", 'R', "修正凯拉斯转职", "修正凱拉斯轉職"),
    INT("pacing", key_repeat_delay_ms, "500", 1, 5000, NULL, 'P', "首次连发等待 (ms)", "首次連發等待 (ms)"),
    INT("pacing", key_repeat_rate_ms, "33", 1, 1000, NULL, 'P', "连发间隔 (ms)", "連發間隔 (ms)"),
    INT("pacing", text_speed, "normal", 0, 2, "normal|fast|instant", 'P', "逐字速度", "逐字速度"),
    INT("pacing", animation_speed, "100", 25, 400, NULL, 'P', "动画速度 (%)", "動畫速度 (%)"),
    INT("pacing", new_game_battle_effect, "full", 0, 1, "full|short", 'P', "新游戏战斗演出", "新遊戲戰鬥演出"),
    INT("pacing", new_game_info_board, "on", 0, 1, "off|on", 'P', "新游戏信息板", "新遊戲資訊板"),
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
    for (size_t i = 0; i < SDL_arraysize(items); ++i) fd_setting_assign(&items[i], default_value(&items[i]));
    fd_keyboard_defaults(&fd2_bindings);
    fd_pad_defaults(&fd2_bindings);
    initialized = true;
}
const fd2_settings *fd2_get_settings(void) {
    if (!initialized) fd2_settings_defaults();
    return &current;
}
bool fd2_settings_gameplay_is_default(void) {
    fd2_get_settings();
    char number[32];
    for (size_t i = 0; i < SDL_arraysize(items); ++i)
        if (items[i].grade != 'H' && strcmp(fd2_setting_text(&items[i], number), items[i].initial))
            return false;
    return true;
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

static bool write_item(SDL_IOStream *out, const fd2_setting *item) {
    char number[32];
    return SDL_IOprintf(out, "%s = %s\n", item->key, fd2_setting_text(item, number)) > 0;
}

/* 同一词法用于读取和更新。未知行（包括注释和未知节）按原字节复制。 */
static bool process_lines(const char *source, char *scratch, SDL_IOStream *out) {
    bool seen[SDL_arraysize(items)] = {false};
    fd_ini_reader reader;
    size_t bom = fd_ini_begin(&reader, source, scratch);
    if (out && bom && SDL_WriteIO(out, source, bom) != bom) return false;
    bool wrote_keyboard = false, wrote_pad = false;
    fd_ini_line line;
    while (fd_ini_next(&reader, &line)) {
        const char *section = reader.section;
        bool known = false;
        if (line.key) {
            if (!SDL_strcasecmp(section, "keyboard")) {
                fd_binding target = fd_binding_parse(&fd2_bindings, line.key);
                known = target.key != SDL_SCANCODE_UNKNOWN;
                if (known && !out) fd_keyboard_read(&fd2_bindings, target, line.value);
            } else if (!SDL_strcasecmp(section, "gamepad")) {
                int index = fd_pad_source(line.key);
                known = index >= 0;
                if (known && !out) fd_pad_read(&fd2_bindings, index, line.value);
            } else for (size_t i = 0; i < SDL_arraysize(items); ++i) {
                if (!SDL_strcasecmp(items[i].section, section) && !SDL_strcasecmp(items[i].key, line.key)) {
                    known = true;
                    if (!out) fd2_setting_set(&items[i], line.value);
                    break;
                }
            }
        }
        if (out && !known && SDL_WriteIO(out, line.raw, line.size) != line.size) return false;
        if (out && line.header && *section) {
            /* 每个已知节原地写全，用户的部分配置也不会产生重复节头。 */
            if (line.raw[line.size - 1] != '\n' && !SDL_WriteU8(out, '\n')) return false;
            if (!wrote_keyboard && !SDL_strcasecmp(section, "keyboard")) {
                if (!fd_keyboard_write(&fd2_bindings, out)) return false;
                wrote_keyboard = true;
            } else if (!wrote_pad && !SDL_strcasecmp(section, "gamepad")) {
                if (!fd_pad_write(&fd2_bindings, out)) return false;
                wrote_pad = true;
            } else for (size_t i = 0; i < SDL_arraysize(items); ++i) {
                if (!seen[i] && !SDL_strcasecmp(items[i].section, section)) {
                    if (!write_item(out, &items[i])) return false;
                    seen[i] = true;
                }
            }
        }
    }
    if (out) {
        if (!wrote_keyboard && (!SDL_IOprintf(out, "\n[keyboard]\n") || !fd_keyboard_write(&fd2_bindings, out)))
            return false;
        if (!wrote_pad && (!SDL_IOprintf(out, "\n[gamepad]\n") || !fd_pad_write(&fd2_bindings, out)))
            return false;
        const char *group = NULL;
        for (size_t i = 0; i < SDL_arraysize(items); ++i) {
            if (seen[i]) continue;
            if (!group || strcmp(group, items[i].section)) {
                group = items[i].section;
                if (!SDL_IOprintf(out, "\n[%s]\n", group)) return false;
            }
            if (!write_item(out, &items[i])) return false;
        }
    }
    return true;
}

static bool process_text(const char *source, SDL_IOStream *out) {
    if (!source) source = "";
    char *scratch = SDL_strdup(source);
    if (!scratch) return false;
    /* 读回前备齐解析缓冲，以免分配失败只还原了部分选项或绑定。 */
    if (!out) fd2_settings_defaults();
    bool ok = process_lines(source, scratch, out);
    SDL_free(scratch);
    return ok;
}

bool fd2_config_restore(const fd2_config_file *file) {
    if (file->source && !file->unreadable) return process_text(file->source, NULL);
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
    return process_text(source, out);
}

fd2_replace_result fd2_config_write(fd2_config_file *file) {
    const fd2_output_policy policy = fd_game_output_policy(&fd2_game_profile, current.game_dir, NULL, 0);
    return fd_config_file_write(file, serialize_settings, NULL, &policy);
}

void fd2_config_close(fd2_config_file *file) {
    fd_config_file_close(file);
}
