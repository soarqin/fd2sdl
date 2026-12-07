#ifndef FD_GAME_PROFILE_H
#define FD_GAME_PROFILE_H

#include "common/fs/host_files.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name, *environment_prefix;
    const char *config_filename, *config_environment;
    const char *save_filename, *save_environment;
    const char *const *required_assets;
    size_t required_asset_count;
    bool portable_config;
} fd_game_profile;

/* 返回非空的环境变量覆盖值。存档路径缺省值由各游戏的配置表应用。 */
const char *fd_game_save_override(const fd_game_profile *profile);

/* 按必需文件顺序检查非空文件。调用方可同时取得各项状态和首个缺项。 */
size_t fd_game_probe_assets(const fd_game_profile *profile, const char *directory,
                           bool *present, const char **first_missing);

/* 输出策略借用目录数组，限该数组的有效期内使用。 */
fd2_output_policy fd_game_output_policy(const fd_game_profile *profile, const char *game_dir,
                                       const char *const *read_only_roots, size_t read_only_count);

#ifdef __cplusplus
}
#endif

#endif
