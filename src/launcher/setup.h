#ifndef FD_SETUP_H
#define FD_SETUP_H
#include "common/settings/settings_text.h"

typedef struct {
    const fd_game_profile *game;
    const char *title, *version;
    const fd_setting *items;
    size_t count;
    fd_bindings *bindings;
    void *data;
    bool zip, keep_sdl;
    void (*reset)(void *data, bool no_config);
    bool (*restore)(const fd_config_file *config, void *data);
    fd2_replace_result (*write)(fd_config_file *config, void *data);
    bool (*quit_requested)(void);
    /* 双盘游戏提供自己的介质检查，dir/ZIP 单资源检查由引导页处理。 */
    bool (*inspect)(void *data, const char *path, bool start);
    void (*describe)(void *data, const fd_setting *selected, bool traditional, char detail[2][256]);
} fd_setup_profile;

/* 1 启动游戏，0 仅保存或退出，-1 宿主错误。 */
int fd_setup_run(const fd_setup_profile *profile, fd_config_file *config, SDL_Window **game_window);
#endif
