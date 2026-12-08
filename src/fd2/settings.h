#ifndef FD2_SETTINGS_H
#define FD2_SETTINGS_H
#include "common/settings/options.h"
#include "common/settings/settings_core.h"

#define FD2_PATH_SIZE 4096

enum {
    FD2_GROWTH_RANDOM = FD_GROWTH_RANDOM,
    FD2_GROWTH_MAX = FD_GROWTH_MAX,
    FD2_GROWTH_MAX_MINUS_ONE = FD_GROWTH_MAX_MINUS_ONE,
    FD2_GROWTH_MIN = FD_GROWTH_MIN
};
enum { FD2_RODMAN_WITHOUT_MITTY, FD2_RODMAN_ALWAYS };
enum {
    FD2_FILTER_NEAREST = FD_FILTER_NEAREST,
    FD2_FILTER_LINEAR = FD_FILTER_LINEAR,
    FD2_FILTER_AUTO = FD_FILTER_AUTO
};

typedef struct {
    int window_scale, fullscreen, scale_mode, filter, aspect_4_3;
    int volume, mute, gamepad_deadzone, show_on_start;
    int key_repeat_delay_ms, key_repeat_rate_ms, text_speed, animation_speed;
    int new_game_battle_effect, new_game_info_board, level_up_growth;
    int rodman_recruitment, fix_level_30_experience, ai_attack_high_defense, disable_rest_healing;
    int fix_kaylas_promotion;
    char game_dir[FD2_PATH_SIZE], save_path[FD2_PATH_SIZE], shader[FD2_PATH_SIZE];
    char renderer[128], device[512];
} fd2_settings;

typedef fd_setting fd2_setting;
typedef fd_config_file fd2_config_file;

const fd2_settings *fd2_get_settings(void);
void fd2_settings_defaults(void);
bool fd2_settings_gameplay_is_default(void);
const fd2_setting *fd2_settings_table(size_t *count);
bool fd2_setting_set(const fd2_setting *item, const char *value);
bool fd2_config_open(fd2_config_file *file, int *argc, char **argv);
fd2_replace_result fd2_config_write(fd2_config_file *file);
bool fd2_config_restore(const fd2_config_file *file);
void fd2_config_close(fd2_config_file *file);
const char *fd2_save_path(void);
/* 在资源树外，通过同目录独占临时文件替换目标。 */
fd2_replace_result fd2_replace_file(const char *path, const void *data, size_t size, const char *game_dir);
#ifndef SDL_PLATFORM_EMSCRIPTEN
/* 每次重读并校验。设置页只检查，启动时才保留整套资源；失败时保留原挂载。 */
bool fd2_zip_load(const char *path, bool mount);
#endif

typedef enum {
    FD2_ANI, FD2_BG, FD2_DATO, FD2_FDFIELD, FD2_FDICON, FD2_FDMUS,
    FD2_FDOTHER, FD2_FDSHAP, FD2_FDTXT, FD2_FIGANI, FD2_SAMPLE, FD2_TAI,
    FD2_ASSET_COUNT
} fd2_asset;
int fd2_check_asset_directory(const char *directory, const char **missing);
bool fd2_set_game_directory(const char *directory);
const char *fd2_asset_path(fd2_asset asset);
extern const char *const fd2_asset_names[FD2_ASSET_COUNT];
#endif
