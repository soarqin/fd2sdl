#include "profile.h"
#include "disc.h"
#include <string.h>

/* 安装目录必需文件，依据 docs/fdps/data-formats.md 的只读扫描。 */
#define FDPS_INSTALL_ASSETS "BACKGRND.VFS", "FIELD.VFS", "FIELD1.VFS", "FIELD2.VFS", "FIGACT.VFS", \
    "FIGHT.VFS", "ICONANI.VFS", "MISC.VFS", "FACE.CEL", "ICON.CEL"

const char *const fdps_hdd_assets[FDPS_HDD_ASSET_COUNT] = {FDPS_INSTALL_ASSETS};

#define CD_FILES(dir) dir "/PACK.VFS", dir "/FD1.VID", dir "/FD1.AUD", \
    dir "/FD2.VID", dir "/FD2.AUD", dir "/END.VID", dir "/END.AUD"
#define TRACK(dir, num) dir "/audio/track" #num ".ogg"
#define COMMON_TRACKS(d) TRACK(d, 02), TRACK(d, 03), TRACK(d, 04), TRACK(d, 05), TRACK(d, 06), \
    TRACK(d, 07), TRACK(d, 08), TRACK(d, 09), TRACK(d, 10), TRACK(d, 11), \
    TRACK(d, 12), TRACK(d, 13), TRACK(d, 14), TRACK(d, 15), TRACK(d, 16)
const char *const fdps_zip_assets[FDPS_ZIP_ASSET_COUNT] = {
    FDPS_INSTALL_ASSETS, "FDPS.EXE", CD_FILES("cd1"), CD_FILES("cd2"),
    COMMON_TRACKS("cd1"), TRACK("cd1", 17), TRACK("cd1", 18), TRACK("cd1", 19),
    TRACK("cd1", 20), TRACK("cd1", 21), TRACK("cd1", 22), COMMON_TRACKS("cd2")
};


const fd_game_profile fdps_game_profile = {
    .name = "fdpssdl",
    .environment_prefix = "FDPSSDL",
    .config_filename = "fdpssdl.cfg",
    .config_environment = "FDPSSDL_CONFIG",
    .save_filename = "FDE.SAV",
    .save_environment = "FDPSSDL_SAVE_PATH",
    .required_assets = fdps_hdd_assets,
    .required_asset_count = FDPS_HDD_ASSET_COUNT,
    .portable_config = true
};

static void path_settings(fdps_paths *paths, fd_setting items[FDPS_PATH_COUNT]) {
    const char *game_dir = ".";
#ifdef SDL_PLATFORM_ANDROID
    /* 原版双盘放在应用专属外部目录，配置和存档仍使用私有工作目录。 */
    const char *external = SDL_GetAndroidExternalStoragePath();
    if (external) game_dir = external;
#endif
#define PATH(field, def, sc, tc) {"paths", #field, sc, tc, 'H', 0, 0, NULL, def, paths->field, sizeof(paths->field)}
    const fd_setting fields[] = {
        PATH(game_dir, game_dir, "选择安装目录", "選擇安裝目錄"),
        PATH(cd1_dir, "", "选择 CD1 目录", "選擇 CD1 目錄"),
        PATH(cd2_dir, "", "选择 CD2 目录", "選擇 CD2 目錄"),
        PATH(save_path, fdps_game_profile.save_filename, "存档路径", "存檔路徑")
    };
#undef PATH
    SDL_memcpy(items, fields, sizeof(fields));
}

static const fd_virtual_key targets[] = {
    {"Up", SDL_SCANCODE_UP}, {"Down", SDL_SCANCODE_DOWN}, {"Left", SDL_SCANCODE_LEFT},
    {"Right", SDL_SCANCODE_RIGHT}, {"Enter", SDL_SCANCODE_RETURN}, {"Space", SDL_SCANCODE_SPACE},
    {"Esc", SDL_SCANCODE_ESCAPE}, {"Tab", SDL_SCANCODE_TAB}, {"Home", SDL_SCANCODE_HOME},
    {"End", SDL_SCANCODE_END}, {"PageUp", SDL_SCANCODE_PAGEUP}, {"PageDown", SDL_SCANCODE_PAGEDOWN},
    {"Delete", SDL_SCANCODE_DELETE}, {"Keypad5", SDL_SCANCODE_KP_5}, {"Z", SDL_SCANCODE_Z},
    {"F1", SDL_SCANCODE_F1}, {"F2", SDL_SCANCODE_F2}, {"F3", SDL_SCANCODE_F3}, {"F4", SDL_SCANCODE_F4},
    {"F5", SDL_SCANCODE_F5}, {"F6", SDL_SCANCODE_F6}, {"F7", SDL_SCANCODE_F7}, {"F8", SDL_SCANCODE_F8},
    {"F9", SDL_SCANCODE_F9}, {"F10", SDL_SCANCODE_F10}, {"F11", SDL_SCANCODE_F11},
    {"B", SDL_SCANCODE_B}, {"H", SDL_SCANCODE_H}, {"L", SDL_SCANCODE_L},
    {"P", SDL_SCANCODE_P}, {"S", SDL_SCANCODE_S}, {"T", SDL_SCANCODE_T}
};
static const SDL_Scancode pad_defaults[FD_PAD_SOURCES] = {
    [SDL_GAMEPAD_BUTTON_DPAD_UP] = SDL_SCANCODE_UP,
    [SDL_GAMEPAD_BUTTON_DPAD_DOWN] = SDL_SCANCODE_DOWN,
    [SDL_GAMEPAD_BUTTON_DPAD_LEFT] = SDL_SCANCODE_LEFT,
    [SDL_GAMEPAD_BUTTON_DPAD_RIGHT] = SDL_SCANCODE_RIGHT,
    [SDL_GAMEPAD_BUTTON_SOUTH] = SDL_SCANCODE_RETURN,
    [SDL_GAMEPAD_BUTTON_EAST] = SDL_SCANCODE_ESCAPE,
    [SDL_GAMEPAD_BUTTON_WEST] = SDL_SCANCODE_F2,
    [SDL_GAMEPAD_BUTTON_NORTH] = SDL_SCANCODE_F1,
    [SDL_GAMEPAD_BUTTON_LEFT_SHOULDER] = SDL_SCANCODE_Z,
    [SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER] = SDL_SCANCODE_Z,
    [SDL_GAMEPAD_BUTTON_BACK] = SDL_SCANCODE_F5,
    [SDL_GAMEPAD_BUTTON_START] = SDL_SCANCODE_SPACE,
    [FD_STICK_UP] = SDL_SCANCODE_UP, [FD_STICK_DOWN] = SDL_SCANCODE_DOWN,
    [FD_STICK_LEFT] = SDL_SCANCODE_LEFT, [FD_STICK_RIGHT] = SDL_SCANCODE_RIGHT,
};
static const fd_binding_profile binding_profile = {targets, SDL_arraysize(targets), pad_defaults};

size_t fdps_settings_table(fdps_settings *settings, fd_setting items[FDPS_SETTING_CAPACITY]) {
#define INT(group, name, def, lo, hi, choices, grade, sc, tc) \
    {group, #name, sc, tc, grade, lo, hi, choices, def, &settings->name, 0}
#define STR(group, name, def, sc, tc) \
    {group, #name, sc, tc, 'H', 0, 0, NULL, def, settings->name, sizeof(settings->name)}
    const fd_setting host[] = {FD_LAUNCHER_OPTIONS, FD_VIDEO_OPTIONS("2", "letterbox"), FD_AUDIO_INPUT_OPTIONS};
#undef INT
#define INT(group, name, def, lo, hi, choices, grade, sc, tc) \
    {group, #name, sc, tc, grade, lo, hi, choices, def, &settings->rules.name, 0}
    const fd_setting rules[] = {FD_GROWTH_OPTION, FD_BATTLE_RULE_OPTIONS};
#undef INT
#define INT(group, name, def, lo, hi, choices, grade, sc, tc) \
    {group, #name, sc, tc, grade, lo, hi, choices, def, &settings->name, 0}
    const fd_setting pacing[] = {FD_PACING_OPTIONS};
#undef INT
#undef STR
    enum { count = FDPS_PATH_COUNT + SDL_arraysize(host) + SDL_arraysize(rules) + SDL_arraysize(pacing) };
    _Static_assert(count <= (int)FDPS_SETTING_CAPACITY, "FDPS settings table capacity");
    path_settings(&settings->paths, items);
    SDL_memcpy(items + FDPS_PATH_COUNT, host, sizeof(host));
    SDL_memcpy(items + FDPS_PATH_COUNT + SDL_arraysize(host), rules, sizeof(rules));
    SDL_memcpy(items + count - SDL_arraysize(pacing), pacing, sizeof(pacing));
    return count;
}

bool fdps_settings_read(fdps_settings *settings, const char *source) {
    fd_setting items[FDPS_SETTING_CAPACITY];
    size_t count = fdps_settings_table(settings, items);
    settings->bindings.profile = &binding_profile;
    return fd_settings_process(source, NULL, items, count, &settings->bindings, NULL);
}

bool fdps_settings_gameplay_is_default(fdps_settings *settings) {
    fd_setting items[FDPS_SETTING_CAPACITY];
    size_t count = fdps_settings_table(settings, items);
    return fd_settings_gameplay_is_default(items, count);
}

bool fdps_paths_read(fdps_paths *paths, const char *source) {
    fd_setting items[FDPS_PATH_COUNT];
    path_settings(paths, items);
    return fd_settings_process(source, NULL, items, SDL_arraysize(items), NULL, NULL);
}

bool fdps_paths_set_directory(fdps_paths *paths, int directory, const char *value) {
    if (directory < FDPS_HDD_PATH || directory > FDPS_CD2_PATH) return false;
    size_t length = SDL_strlen(value);
    /* INI 会去掉首尾空白。已选路径写回再读时必须仍指向同一目录。 */
    if (length && (strchr(" \t", value[0]) || strchr(" \t", value[length - 1]))) return false;
    fd_setting items[FDPS_PATH_COUNT];
    path_settings(paths, items);
    return fd_setting_assign(&items[directory], value);
}

static bool serialize_settings(const char *source, SDL_IOStream *out, void *data) {
    fdps_settings *settings = data;
    fd_setting items[FDPS_SETTING_CAPACITY];
    size_t count = fdps_settings_table(settings, items);
    return fd_settings_process(source, out, items, count, &settings->bindings, NULL);
}

/* ZIP 自身是只读路径；构造输出策略时不必加载其中的文件。 */
static const char *protected_cd(const fdps_disc *paths, int number) {
    SDL_PathInfo info;
    if (SDL_GetPathInfo(paths->roots[0], &info) && info.type == SDL_PATHTYPE_FILE)
        return paths->roots[0];
    return paths->roots[number];
}

fd2_replace_result fdps_settings_write(fd_config_file *file, fdps_settings *settings) {
    const fdps_paths *paths = &settings->paths;
    if (!file->path || file->unreadable) {
        SDL_SetError("configuration is read-only");
        return FD2_REPLACE_FAILED;
    }
    /* cwd 与安装目录重合时，仍保护已核实的原版安装文件。 */
    const char *assets[FDPS_HDD_ASSET_COUNT + 5] = {
        [FDPS_HDD_ASSET_COUNT] = "FDPS.EXE", "FD.EXE", fdps_game_profile.save_filename, "Disk.No", "DIG.INI"
    };
    for (size_t i = 0; i < FDPS_HDD_ASSET_COUNT; ++i) assets[i] = fdps_hdd_assets[i];
    fdps_paths original;
    fdps_disc old = {0}, selected = {0};
    fd2_replace_result result = FD2_REPLACE_FAILED;
    if (!fdps_paths_read(&original, file->source) ||
        fdps_disc_init_paths(&old, original.game_dir, original.cd1_dir, original.cd2_dir) != 0 ||
        fdps_disc_init_paths(&selected, paths->game_dir, paths->cd1_dir, paths->cd2_dir) != 0) goto done;
    const char *before_roots[] = {protected_cd(&old, 1), protected_cd(&old, 2)};
    const fd2_output_policy before = {old.roots[0], assets, SDL_arraysize(assets), before_roots, 2};
    /* 编辑路径也不能将配置写回此前指向的只读介质。 */
    if (!fd2_can_replace_file_with_policy(file->path, &before)) goto done;
    const char *selected_roots[] = {protected_cd(&selected, 1), protected_cd(&selected, 2)};
    const fd2_output_policy policy = {selected.roots[0], assets, SDL_arraysize(assets), selected_roots, 2};
    result = fd_config_file_write(file, serialize_settings, settings, &policy);
done:
    fdps_disc_close(&selected);
    fdps_disc_close(&old);
    return result;
}

const char *fdps_save_path(const fdps_paths *paths) {
    const char *override = fd_game_save_override(&fdps_game_profile);
    return override ? override : paths->save_path;
}
