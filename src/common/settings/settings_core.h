#ifndef FD_SETTINGS_CORE_H
#define FD_SETTINGS_CORE_H

#include <SDL3/SDL.h>
#include "common/game_profile.h"

typedef struct {
    const char *section, *key, *label_simplified, *label_traditional;
    char grade;
    int min, max;
    const char *choices, *initial; /* choices 以 | 分隔；字符串的 capacity 非零。 */
    void *value;
    size_t capacity;
} fd_setting;

bool fd_setting_assign(const fd_setting *item, const char *value);
const char *fd_setting_text(const fd_setting *item, char number[32]);

typedef struct {
    char *path, *source;
    bool found, setup, unreadable;
} fd_config_file;

/* 读取配置快照并移除通用启动参数。无文件、禁用和不可读状态由调用方应用默认值。 */
bool fd_config_file_open(fd_config_file *file, const fd_game_profile *profile, int *argc, char **argv);
fd2_replace_result fd_config_file_write(fd_config_file *file,
                                       bool (*serialize)(const char *, SDL_IOStream *, void *),
                                       void *userdata,
                                       const fd2_output_policy *policy);
void fd_config_file_close(fd_config_file *file);

#endif
